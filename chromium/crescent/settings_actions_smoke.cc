// Copyright 2026 Crescent Authors. MIT License.
// Behavioral invariants: cancellation/policy cannot cause partial mutations,
// Profile labels never redefine identity, and counts diagnose corrupt data.
#include "crescent/theme_test_support.h"
#include "crescent/command_actions.h"
#include "crescent/config_service.h"
#include "crescent/profile_look.h"
#include "crescent/theme_choices.h"
#include "crescent/theme_files.h"
#include "base/run_loop.h"
#include "base/test/task_environment.h"
#include "base/test/test_timeouts.h"
#include "components/prefs/testing_pref_service.h"
#include "build/build_config.h"
#include "crescent/crescent_export.h"
#include "crescent/default_browser_policy.h"
#include "crescent/import_review.h"
#include "crescent/menu_bar.h"
#include "crescent/onboarding_spaces.h"
#include "crescent/settings_actions.h"
#include "crescent/settings_pref_observations.h"
#include "crescent/settings_features.h"
#include "crescent/settings_profile_counts.h"
#include "crescent/settings_shortcut_catalog.h"
#include "crescent/settings_shortcuts.h"
#include "crescent/sidebar_commands.h"
#include "base/files/scoped_temp_dir.h"
#include "base/at_exit.h"
#include "base/check.h"
#include "base/command_line.h"
#include "base/files/file_util.h"
#include "base/json/json_reader.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/functional/function_ref.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "components/prefs/in_memory_pref_store.h"
#include "components/prefs/pref_change_registrar.h"
#include "components/prefs/pref_registry_simple.h"
#include "components/prefs/pref_service_factory.h"
#include <iostream>
#include <string_view>
namespace {

// The Theme section of a Profile's page (crescent/theme_choices.h): what the cards and dots are and what pressing them writes. The views draw these.
struct ProfileThemePrefs {
  ProfileThemePrefs() {
    prefs.registry()->RegisterStringPref(crescent::kThemePref, "prism");
    prefs.registry()->RegisterDictionaryPref(crescent::kThemeOptionsPref);
    prefs.registry()->RegisterStringPref(crescent::kAppearanceModePref, crescent::kAppearanceSpectrum);
  }
  crescent::ThemeSettings Now() { return crescent::ReadThemeSettings(&prefs); }
  std::string Theme() { return prefs.GetString(crescent::kThemePref); }
  const base::DictValue& Stored() {
    const base::DictValue* stored = crescent::StoredThemeOptions(&prefs, Theme());
    CHECK(stored) << Theme();
    return *stored;
  }
  TestingPrefServiceSimple prefs;
};

std::string StoredText(const base::DictValue& dict, const char* key) {
  const std::string* value = dict.FindString(key);
  return value ? *value : std::string();
}

const crescent::ThemeCardChoice* SelectedCard(const std::vector<crescent::ThemeCardChoice>& cards) {
  const crescent::ThemeCardChoice* selected = nullptr;
  for (const auto& card : cards) {
    if (!card.selected) continue;
    CHECK(!selected);
    selected = &card;
  }
  return selected;
}

std::vector<std::string> CardNames(const std::vector<crescent::ThemeCardChoice>& cards) {
  std::vector<std::string> names;
  for (const auto& card : cards) names.push_back(base::UTF16ToUTF8(card.accessible_name));
  return names;
}

void ProfileThemeSection() {
  using crescent::ShadeDotKind;
  using crescent::ShadeDotPress;
  using crescent::Theme;
  base::ScopedTempDir folder;
  CHECK(folder.CreateUniqueTempDir());
  const base::FilePath config_folder = folder.GetPath().AppendASCII("config");
  const base::FilePath themes = config_folder.AppendASCII("themes");
  auto write = [&](const std::string& id, const std::string& text) {
    CHECK(base::CreateDirectory(themes.AppendASCII(id)));
    CHECK(base::WriteFile(themes.AppendASCII(id).AppendASCII("crescent.toml"), text));
  };
  write("zulu", "name = \"Zulu\"\nbase = \"afterglow\"\n");
  write("harbor", "name = \"harbor\"\nbase = \"lumen\"\n");
  write("broken", "name = \"Broken\"\nbase = \"nowhere\"\n");
  crescent::ConfigServiceOptions options;
  options.config_folder = config_folder;
  options.defaults_folder = crescent::ShippedDefaultsForTesting();
  options.may_save_themes = true;
  options.status_file = folder.GetPath().AppendASCII("config-status.json");
  const crescent::ShippedThemes shipped = crescent::ReadShippedThemes(options.defaults_folder);
  auto service = std::make_unique<crescent::ConfigService>(std::move(options));
  crescent::SetUserThemes(crescent::ReadUserThemes(config_folder, shipped.files).themes);
  {
    base::RunLoop loop;
    auto subscription = service->Subscribe(loop.QuitClosure());
    service->Start();
    if (!service->loaded()) loop.Run();
  }

  ProfileThemePrefs profile;
  // The five, then the person's own by name (a folder that did not load has no card), then Custom….
  auto cards = crescent::ProfileThemeCards(profile.Now());
  CHECK(CardNames(cards) == (std::vector<std::string>{"Use Prism", "Use Afterglow", "Use Lumen", "Use Eclipse", "Use Meridian",
                                                      "Use harbor", "Use Zulu", "Custom theme\xE2\x80\xA6"}));
  CHECK(cards.back().custom && !cards.back().selected && cards.back().tag.empty());
  for (size_t i = 0; i + 1 < cards.size(); ++i) CHECK(cards[i].tag == (i < 5 ? u"" : u"yours"));
  // A theme that is synced says so; a built-in one never does.
  for (const auto& card : crescent::ProfileThemeCards(profile.Now(), {"harbor", "prism"})) {
    CHECK(card.tag == (card.custom || card.theme.built_in() ? u"" : card.theme.id == "harbor" ? u"synced" : u"yours"));
  }
  CHECK(SelectedCard(cards) && SelectedCard(cards)->theme.id == "prism");
  CHECK(crescent::ProfileShadeDots(profile.Now()).empty());  // Prism has a colour mode, no dots

  // Choosing a card writes the theme.
  CHECK(crescent::ChooseProfileTheme(&profile.prefs, cards[1].theme));
  CHECK_EQ(profile.Theme(), "afterglow");
  CHECK_EQ(SelectedCard(crescent::ProfileThemeCards(profile.Now()))->theme.id, "afterglow");
  CHECK(!crescent::ChooseProfileTheme(&profile.prefs, cards[1].theme));

  // A dot for each shade in order, then "+". The selected one edits; another chooses.
  auto dots = crescent::ProfileShadeDots(profile.Now());
  const auto shades = crescent::ThemePresets(Theme::kAfterglow);
  CHECK_EQ(dots.size(), shades.size() + 1);
  for (size_t i = 0; i < shades.size(); ++i) {
    CHECK(dots[i].kind == ShadeDotKind::kShade);
    CHECK_EQ(dots[i].preset, shades[i].id);
    CHECK(dots[i].colours.size() >= 2);
  }
  CHECK(dots.back().kind == ShadeDotKind::kAdd && crescent::PressOf(dots.back()) == ShadeDotPress::kEdit);
  CHECK(dots[0].selected && crescent::PressOf(dots[0]) == ShadeDotPress::kEdit);
  CHECK(!dots[1].selected && crescent::PressOf(dots[1]) == ShadeDotPress::kChoose);
  CHECK(crescent::ChooseProfileShade(&profile.prefs, dots[1].preset));
  CHECK_EQ(StoredText(profile.Stored(), "preset"), dots[1].preset);
  CHECK(crescent::ProfileShadeDots(profile.Now())[1].selected);

  // Colours picked are written and show as a selected dot before "+".
  auto write_look = [&](const crescent::ThemeSettings& look) { CHECK(crescent::WriteThemeSettings(&profile.prefs, look)); };
  write_look(crescent::WithColours(profile.Now(), crescent::PrismRGB(0x11, 0x22, 0x33), std::nullopt, std::nullopt));
  CHECK_EQ(StoredText(profile.Stored(), "custom1"), "#112233");
  CHECK_EQ(crescent::ColourCount(profile.Now()), 1);
  write_look(crescent::ProfileColoursForCount(&profile.prefs, profile.Now(), 3));
  CHECK_EQ(StoredText(profile.Stored(), "custom1"), "#112233");
  CHECK(!StoredText(profile.Stored(), "custom2").empty() && !StoredText(profile.Stored(), "custom3").empty());
  CHECK_EQ(crescent::ColourCount(profile.Now()), 3);
  write_look(crescent::ProfileColoursForCount(&profile.prefs, profile.Now(), 2));
  CHECK(!StoredText(profile.Stored(), "custom2").empty() && StoredText(profile.Stored(), "custom3").empty());
  crescent::ThemeSettings levels = profile.Now();
  levels.chosen_grain = 12;
  levels.chosen_glow = 34;
  write_look(levels);
  CHECK_EQ(profile.Stored().FindInt("grain").value_or(-1), 12);
  CHECK_EQ(profile.Stored().FindInt("glow").value_or(-1), 34);
  dots = crescent::ProfileShadeDots(profile.Now());
  CHECK_EQ(dots.size(), shades.size() + 2);
  CHECK(dots[shades.size()].kind == ShadeDotKind::kPicked && dots[shades.size()].selected);
  CHECK_EQ(dots[shades.size()].colours.size(), 2u);
  CHECK(!dots[0].selected && crescent::PressOf(dots[0]) == ShadeDotPress::kChoose);
  // Shuffle writes new colours and keeps the texture.
  crescent::ThemeSettings textured = profile.Now();
  textured.chosen_texture = crescent::SidebarTexture::kDots;
  const crescent::ThemeSettings shuffled = crescent::ShuffledProfileLook(textured, 7);
  CHECK(shuffled.custom1 && shuffled.custom1 != textured.custom1 && shuffled.texture() == crescent::SidebarTexture::kDots);
  // Choosing a dot takes the picked colours away.
  CHECK(crescent::ChooseProfileShade(&profile.prefs, dots[0].preset));
  CHECK(StoredText(profile.Stored(), "custom1").empty() && StoredText(profile.Stored(), "custom2").empty());

  // Rules that take one colour: Shuffle leaves grain and glow, which they do not paint.
  CHECK(crescent::ChooseProfileTheme(&profile.prefs, Theme::kLumen));
  CHECK_EQ(crescent::ColourCount(profile.Now()), 1);
  const crescent::ThemeSettings lumen = crescent::ShuffledProfileLook(profile.Now(), 3);
  CHECK(lumen.theme.id == "lumen" && lumen.custom1 && !lumen.custom2 && lumen.grain() == profile.Now().grain() && lumen.glow() == profile.Now().glow());
  CHECK(crescent::ChooseProfileTheme(&profile.prefs, Theme::kAfterglow));

  // Save as Theme: the new theme has a card of its own, selected, with "yours".
  write_look(crescent::WithColours(profile.Now(), crescent::PrismRGB(0xC2, 0x3A, 0x6B), crescent::PrismRGB(0x2B, 0x6C, 0xB0), std::nullopt));
  const crescent::ThemeTokens before = crescent::ResolveTheme(profile.Now(), true);
  crescent::ConfigThemeResult result;
  {
    base::RunLoop loop;
    service->SaveTheme(crescent::MakeSavedTheme(profile.Now(), service->themes(), "My Evening"),
                       base::BindOnce(
                           [](crescent::ConfigThemeResult* out, base::OnceClosure done, crescent::ConfigThemeResult answer) {
                             *out = std::move(answer);
                             std::move(done).Run();
                           },
                           &result, loop.QuitClosure()));
    loop.Run();
  }
  CHECK(result.ok) << result.message;
  const crescent::UserTheme* own = crescent::FindUserTheme(result.id);
  CHECK(own);
  CHECK(crescent::UseSavedThemeForProfile(&profile.prefs, own->Ref()));
  CHECK_EQ(profile.Theme(), "my-evening");
  CHECK(crescent::ResolveTheme(profile.Now(), true) == before);
  // The new theme's file holds the grain and glow set before saving, so the Profile stores none of its own.
  CHECK_EQ(own->data.grain, 12);
  CHECK_EQ(own->data.glow, 34);
  for (const char* key : {"grain", "glow", "scheme", "texture"}) CHECK(!profile.Stored().Find(key)) << key;
  cards = crescent::ProfileThemeCards(profile.Now());
  CHECK_EQ(cards.size(), 9u);
  CHECK(SelectedCard(cards) && SelectedCard(cards)->theme.id == "my-evening" && SelectedCard(cards)->tag == u"yours");
  CHECK(cards.back().custom);

  // A theme that is not on this computer: no card is selected, and there are no shades to choose.
  base::DictValue stored;
  stored.SetByDottedPath("gone.rules", "afterglow");
  stored.SetByDottedPath("gone.name", "Gone");
  profile.prefs.SetDict(crescent::kThemeOptionsPref, std::move(stored));
  profile.prefs.SetString(crescent::kThemePref, "gone");
  CHECK(crescent::ThemeMissing(profile.Now().theme));
  CHECK(crescent::ThemeName(profile.Now().theme) == u"Gone");
  CHECK(!SelectedCard(crescent::ProfileThemeCards(profile.Now())));
  dots = crescent::ProfileShadeDots(profile.Now());
  CHECK_EQ(dots.size(), 1u);
  CHECK(dots[0].kind == ShadeDotKind::kAdd);

  service.reset();
  base::RunLoop().RunUntilIdle();
  crescent::SetUserThemes({});
  std::cout << "PROFILE_THEME_SECTION_PASS\n";
}

// The colour bubble's changes and the page's grain and glow (crescent/profile_look.h): when they are written, what Undo puts back, and what the section does
// with them (crescent/theme_choices.h).
// Of grain, glow, scheme and texture, those a stored dict holds.
std::string StoredOfFour(const base::DictValue& stored) {
  std::string kept;
  for (const char* key : {"grain", "glow", "scheme", "texture"}) {
    if (stored.Find(key)) kept += std::string(key) + " ";
  }
  return kept;
}

// Only what the person set, and the theme does not say itself, is stored (crescent/themes.h).
void ThemeValuesStored() {
  using crescent::Theme;
  const crescent::PrismColor first = crescent::PrismRGB(0x11, 0x22, 0x33);
  {
    // Choosing a theme or a shade, and changing colours, store none of them.
    ProfileThemePrefs profile;
    CHECK(crescent::ChooseProfileTheme(&profile.prefs, Theme::kAfterglow));
    CHECK_EQ(StoredOfFour(profile.Stored()), "");
    CHECK(crescent::ChooseProfileShade(&profile.prefs, "dusk"));
    CHECK_EQ(StoredOfFour(profile.Stored()), "");
    crescent::ProfileLookDraft draft(&profile.prefs, base::DoNothing());
    draft.SetColors(first, std::nullopt, std::nullopt);
    draft.SetColourCount(3);
    draft.Flush();
    CHECK_EQ(StoredText(profile.Stored(), "custom1"), "#112233");
    CHECK_EQ(StoredOfFour(profile.Stored()), "");
    // Set, a value is stored; set back to the theme's own, its key goes, and no other.
    draft.SetGrain(7);
    draft.SetGlow(9);
    draft.Flush();
    CHECK(crescent::ChooseProfileScheme(&profile.prefs, 2));
    CHECK(crescent::ChooseProfileTexture(&profile.prefs, 3));
    CHECK_EQ(StoredOfFour(profile.Stored()), "grain glow scheme texture ");
    draft.SetGrain(crescent::ThemeData(Theme::kAfterglow).grain);
    draft.Flush();
    CHECK_EQ(StoredOfFour(profile.Stored()), "glow scheme texture ");
    draft.SetGlow(crescent::ThemeData(Theme::kAfterglow).glow);
    draft.Flush();
    CHECK_EQ(StoredOfFour(profile.Stored()), "scheme texture ");
    CHECK(crescent::ChooseProfileScheme(&profile.prefs, 0));
    CHECK_EQ(StoredOfFour(profile.Stored()), "texture ");
    CHECK(crescent::ChooseProfileTexture(&profile.prefs, 0));
    CHECK_EQ(StoredOfFour(profile.Stored()), "");
    CHECK_EQ(StoredText(profile.Stored(), "custom1"), "#112233");
  }
  {
    // Undo puts back the stored dict as it was, keys that were not there still not there.
    ProfileThemePrefs profile;
    base::DictValue options;
    options.SetByDottedPath("afterglow.preset", "dusk");
    options.SetByDottedPath("afterglow.later", 4);
    profile.prefs.SetString(crescent::kThemePref, "afterglow");
    profile.prefs.SetDict(crescent::kThemeOptionsPref, options.Clone());
    crescent::ProfileLookDraft draft(&profile.prefs, base::DoNothing());
    draft.SetGrain(7);
    draft.Flush();
    draft.SetColors(first, std::nullopt, std::nullopt);
    draft.Flush();
    CHECK_EQ(StoredOfFour(profile.Stored()), "grain ");
    CHECK(draft.Undo());
    CHECK(draft.Undo());
    CHECK_EQ(profile.prefs.GetDict(crescent::kThemeOptionsPref), options);
  }
  {
    // Moving to Afterglow for a second colour carries what was set, and what showed that is not Afterglow's own.
    crescent::UserTheme mist;
    mist.id = "mist";
    mist.rules = Theme::kLumen;
    mist.data = crescent::ThemeData(Theme::kLumen);
    mist.data.grain = 5;
    std::vector<crescent::UserTheme> themes;
    themes.push_back(std::move(mist));
    crescent::SetUserThemes(std::move(themes));
    auto carried = [](const crescent::ThemeSettings& from) {
      const crescent::ThemeSettings two = crescent::ColoursForCount(from, 2);
      CHECK(two.theme.id == "afterglow");
      CHECK(two.grain() == from.grain() && two.glow() == from.glow() && two.scheme() == from.scheme() && two.texture() == from.texture());
      return StoredOfFour(crescent::ThemeSettingsToDict(two));
    };
    crescent::ThemeSettings lumen = crescent::DefaultThemeSettings(Theme::kLumen);
    CHECK_EQ(carried(lumen), "");
    lumen.SetGrain(7);
    CHECK_EQ(carried(lumen), "grain ");
    crescent::ThemeSettings own = crescent::DefaultThemeSettings(crescent::FindUserTheme("mist")->Ref());
    CHECK_EQ(carried(own), "grain ");  // 5 is the theme's, not Afterglow's
    own.SetGrain(crescent::ThemeData(Theme::kAfterglow).grain);
    CHECK_EQ(carried(own), "");  // set, and Afterglow's own
    CHECK_EQ(StoredOfFour(crescent::ThemeSettingsToDict(crescent::WithColours(crescent::DefaultThemeSettings(Theme::kPrism), first, std::nullopt, std::nullopt))), "");
    ProfileThemePrefs profile;
    CHECK(crescent::ChooseProfileTheme(&profile.prefs, Theme::kLumen));
    crescent::ProfileLookDraft draft(&profile.prefs, base::DoNothing());
    draft.SetColourCount(2);
    draft.Flush();
    CHECK_EQ(profile.Theme(), "afterglow");
    CHECK_EQ(StoredOfFour(profile.Stored()), "");
    crescent::SetUserThemes({});
  }
  std::cout << "THEME_VALUES_STORED_PASS\n";
}

void ProfileThemeEdits(base::test::TaskEnvironment& time) {
  using crescent::LookSource;
  using crescent::PrismRGB;
  using crescent::ShadeDotKind;
  using crescent::ShadeDotPress;
  using crescent::Theme;
  using crescent::ThemeFocusTarget;

  base::ScopedTempDir folder;
  CHECK(folder.CreateUniqueTempDir());
  const base::FilePath dusk = folder.GetPath().AppendASCII("themes").AppendASCII("slow-dusk");
  CHECK(base::CreateDirectory(dusk));
  CHECK(base::WriteFile(dusk.AppendASCII("colors.toml"),
                        "accent = \"#80a8f0\"\nbackground = \"#16181f\"\nforeground = \"#e6e8ee\"\ncolor1 = \"#f08090\"\ncolor2 = \"#90c870\"\n"
                        "color3 = \"#d8b070\"\ncolor4 = \"#7ca0ea\"\ncolor5 = \"#b098e8\"\ncolor6 = \"#80c8f0\"\n"));
  crescent::SetUserThemes(
      crescent::ReadUserThemes(folder.GetPath(), crescent::ReadShippedThemes(crescent::ShippedDefaultsForTesting()).files).themes);
  const crescent::UserTheme* palette = crescent::FindUserTheme("slow-dusk");
  CHECK(palette && palette->Ref().rules == Theme::kPalette);

  // A change is written soon after it is made, a few times a second while changes keep coming.
  {
    ProfileThemePrefs profile;
    CHECK(crescent::ChooseProfileTheme(&profile.prefs, Theme::kAfterglow));
    int writes = 0, changes = 0;
    PrefChangeRegistrar watch;
    watch.Init(&profile.prefs);
    watch.Add(crescent::kThemeOptionsPref, base::BindRepeating([](int* count) { ++*count; }, &writes));
    crescent::ProfileLookDraft draft(&profile.prefs, base::BindRepeating([](int* count) { ++*count; }, &changes));
    draft.SetGrain(10);
    CHECK_EQ(draft.settings().grain(), 10);  // shown at once
    CHECK_EQ(changes, 1);
    time.FastForwardBy(base::Milliseconds(60));
    draft.SetGrain(30);
    CHECK_EQ(writes, 0);
    time.FastForwardBy(base::Milliseconds(40));  // 100 ms after the first change, not after the last
    CHECK_EQ(writes, 1);
    CHECK_EQ(profile.Stored().FindInt("grain").value_or(-1), 30);

    // The end of a gesture writes at once.
    draft.BeginGesture();
    draft.SetGlow(5);
    CHECK_EQ(writes, 1);
    draft.EndGesture();
    CHECK_EQ(writes, 2);
    CHECK_EQ(profile.Stored().FindInt("glow").value_or(-1), 5);

    // Nothing is read back over a change that is still to be written; one made elsewhere otherwise is taken up.
    draft.SetGrain(33);
    crescent::ThemeSettings elsewhere = profile.Now();
    elsewhere.chosen_grain = 70;
    CHECK(crescent::WriteThemeSettings(&profile.prefs, elsewhere));
    CHECK_EQ(draft.settings().grain(), 33);
    time.FastForwardBy(base::Milliseconds(100));
    CHECK_EQ(profile.Stored().FindInt("grain").value_or(-1), 33);
    elsewhere.chosen_grain = 71;
    CHECK(crescent::WriteThemeSettings(&profile.prefs, elsewhere));
    CHECK_EQ(draft.settings().grain(), 71);

    // Letting go writes what is waiting, and nothing is followed or changed after.
    draft.SetGrain(44);
    draft.Detach();
    CHECK_EQ(profile.Stored().FindInt("grain").value_or(-1), 44);
    const int told = changes;
    elsewhere.chosen_grain = 45;
    CHECK(crescent::WriteThemeSettings(&profile.prefs, elsewhere));
    draft.SetGrain(46);
    CHECK(!draft.Undo());
    CHECK_EQ(changes, told);
    CHECK_EQ(draft.settings().grain(), 44);
    time.FastForwardBy(base::Seconds(1));
    CHECK_EQ(profile.Stored().FindInt("grain").value_or(-1), 45);
  }

  // A Profile that goes away takes its prefs with it: once let go of, the draft observes nothing on them and may outlive them.
  {
    auto profile = std::make_unique<ProfileThemePrefs>();
    crescent::ProfileLookDraft draft(&profile->prefs, base::DoNothing());
    CHECK(draft.following());
    draft.Detach();
    CHECK(!draft.following());
    profile.reset();
  }

  // A write that fails shows what the Profile has; where the prefs cannot be written, nothing changes anything.
  {
    ProfileThemePrefs profile;
    CHECK(crescent::ChooseProfileTheme(&profile.prefs, Theme::kAfterglow));
    crescent::ProfileLookDraft draft(&profile.prefs, base::DoNothing());
    draft.SetGrain(55);
    profile.prefs.SetManagedPref(crescent::kThemePref, base::Value("lumen"));
    CHECK_EQ(draft.settings().grain(), 55);
    time.FastForwardBy(base::Milliseconds(100));
    CHECK_EQ(draft.settings().theme.id, "lumen");
    CHECK(!crescent::ThemePrefsWritable(&profile.prefs));
    const base::DictValue before = profile.prefs.GetDict(crescent::kThemeOptionsPref).Clone();
    CHECK(!crescent::ChooseProfileTheme(&profile.prefs, Theme::kEclipse));
    CHECK(!crescent::ChooseProfileShade(&profile.prefs, "dusk"));
    CHECK(!crescent::ChooseProfileColours(&profile.prefs, {PrismRGB(1, 2, 3), std::nullopt, std::nullopt}));
    CHECK(!crescent::ChooseProfileScheme(&profile.prefs, 2));
    CHECK(!crescent::ChooseProfileTexture(&profile.prefs, 3));
    draft.SetColourCount(3);
    draft.MoveToPickedRules();
    draft.Undo();
    time.FastForwardBy(base::Seconds(1));
    CHECK(profile.prefs.GetDict(crescent::kThemeOptionsPref) == before);
  }

  // Undo puts the stored theme back exactly, keys included.
  {
    ProfileThemePrefs profile;
    // Colours picked on Afterglow, one of each, with a key of a later version; Lumen has an entry too.
    CHECK(crescent::ChooseProfileTheme(&profile.prefs, Theme::kAfterglow));
    CHECK(crescent::ChooseProfileColours(&profile.prefs, {PrismRGB(0x10, 0x20, 0x30), PrismRGB(0x40, 0x50, 0x60), PrismRGB(0x70, 0x80, 0x90)}));
    base::DictValue options = profile.prefs.GetDict(crescent::kThemeOptionsPref).Clone();
    options.SetByDottedPath("afterglow.later", "kept");
    options.SetByDottedPath("lumen.later", "also");
    profile.prefs.SetDict(crescent::kThemeOptionsPref, std::move(options));
    const base::DictValue start = profile.prefs.GetDict(crescent::kThemeOptionsPref).Clone();

    crescent::ProfileLookDraft draft(&profile.prefs, base::DoNothing());
    CHECK(!draft.CanUndo());
    auto change_and_undo = [&](const char* what, base::FunctionRef<void()> change) {
      const base::DictValue before = profile.prefs.GetDict(crescent::kThemeOptionsPref).Clone();
      const std::string theme = profile.Theme();
      change();
      time.FastForwardBy(base::Seconds(1));
      CHECK(profile.prefs.GetDict(crescent::kThemeOptionsPref) != before || profile.Theme() != theme) << what;
      CHECK(draft.CanUndo()) << what;
      CHECK(draft.Undo()) << what;
      CHECK(profile.prefs.GetDict(crescent::kThemeOptionsPref) == before) << what << profile.prefs.GetDict(crescent::kThemeOptionsPref);
      CHECK_EQ(profile.Theme(), theme) << what;
      CHECK(draft.settings() == profile.Now()) << what;
    };
    change_and_undo("colour", [&] { draft.SetColors(PrismRGB(0xAA, 0, 0), std::nullopt, std::nullopt); });
    change_and_undo("count", [&] { draft.SetColourCount(1); });
    change_and_undo("shuffle", [&] { draft.Shuffle(11); });
    change_and_undo("grain", [&] { draft.SetGrain(3); });
    change_and_undo("glow", [&] { draft.SetGlow(4); });

    // Colours 3, 1, 3 gives other second and third colours; two steps back are the ones picked.
    draft.SetColourCount(1);
    draft.SetColourCount(3);
    time.FastForwardBy(base::Seconds(1));
    CHECK_EQ(crescent::ColourCount(profile.Now()), 3);
    CHECK(profile.Now().custom2 != PrismRGB(0x40, 0x50, 0x60));
    CHECK(draft.Undo());
    CHECK(draft.Undo());
    CHECK(profile.prefs.GetDict(crescent::kThemeOptionsPref) == start);

    // Undone before it is written, and a drag with its keyboard steps is one step.
    draft.SetGrain(8);
    CHECK(draft.Undo());
    time.FastForwardBy(base::Seconds(1));
    CHECK(profile.prefs.GetDict(crescent::kThemeOptionsPref) == start);
    draft.BeginGesture();
    draft.SetColors(PrismRGB(1, 1, 1), std::nullopt, std::nullopt, LookSource::kField);
    time.FastForwardBy(base::Seconds(2));
    draft.SetColors(PrismRGB(2, 2, 2), std::nullopt, std::nullopt, LookSource::kField);
    draft.EndGesture();
    CHECK(draft.Undo());
    CHECK(profile.prefs.GetDict(crescent::kThemeOptionsPref) == start);
    CHECK(!draft.CanUndo() && !draft.Undo());

    // A move to Afterglow, from rules with one colour or none, goes back too.
    CHECK(crescent::ChooseProfileTheme(&profile.prefs, Theme::kLumen));
    change_and_undo("lumen to two colours", [&] { draft.SetColourCount(2); });
    CHECK(crescent::ChooseProfileTheme(&profile.prefs, Theme::kPrism));
    change_and_undo("the Custom card on Prism", [&] {
      draft.MoveToPickedRules();
      CHECK_EQ(profile.Theme(), "afterglow");  // at once
    });
    change_and_undo("a colour on Prism", [&] { draft.SetColors(PrismRGB(0, 0xAA, 0), std::nullopt, std::nullopt); });
    change_and_undo("shuffle on Prism", [&] {
      draft.Shuffle(5);
      CHECK_EQ(draft.settings().theme.id, "afterglow");
      CHECK(draft.settings().custom1);
    });
  }

  // On a Profile with nothing of its own, Undo leaves it with nothing of its own.
  {
    ProfileThemePrefs profile;
    crescent::ProfileLookDraft draft(&profile.prefs, base::DoNothing());
    draft.MoveToPickedRules();
    CHECK(profile.prefs.GetUserPrefValue(crescent::kThemePref));
    CHECK(draft.Undo());
    CHECK(!profile.prefs.GetUserPrefValue(crescent::kThemePref));
    CHECK(!profile.prefs.GetUserPrefValue(crescent::kThemeOptionsPref));
  }

  // More colours than the rules blend: the look moves to Afterglow with its scheme, grain, glow and texture. Both editors ask the same.
  {
    crescent::ThemeSettings look = crescent::DefaultThemeSettings(Theme::kLumen);
    look.custom1 = PrismRGB(0x12, 0x34, 0x56);
    look.chosen_scheme = crescent::ThemeScheme::kDark;
    look.chosen_grain = 7;
    look.chosen_glow = 9;
    look.chosen_texture = crescent::SidebarTexture::kDots;
    const crescent::ThemeSettings two = crescent::ColoursForCount(look, 2);
    CHECK(two.theme.id == "afterglow" && two.custom1 == look.custom1 && two.custom2 && !two.custom3);
    CHECK(two.scheme() == look.scheme() && two.grain() == 7 && two.glow() == 9 && two.texture() == look.texture());
    CHECK(two.custom2 == crescent::Turned(*look.custom1, crescent::kColourStep));
    CHECK(crescent::ColoursForCount(two, 3).custom3 == crescent::Turned(*look.custom1, -crescent::kColourStep));

    ProfileThemePrefs profile;
    CHECK(crescent::WriteThemeSettings(&profile.prefs, look));
    CHECK(crescent::ProfileColoursForCount(&profile.prefs, profile.Now(), 2) == two);
    // Where Afterglow has colours picked there, the count asked for still wins, from the look on screen; Undo gives Afterglow's own colours back exactly.
    CHECK(crescent::ChooseProfileTheme(&profile.prefs, Theme::kAfterglow));
    CHECK(crescent::ChooseProfileColours(&profile.prefs, {PrismRGB(9, 8, 7), PrismRGB(6, 5, 4), std::nullopt}));
    CHECK(crescent::ChooseProfileTheme(&profile.prefs, Theme::kLumen));
    const base::DictValue before = profile.Stored().Clone();
    crescent::ProfileLookDraft draft(&profile.prefs, base::DoNothing());
    for (const int count : {2, 3}) {
      draft.SetColourCount(count);
      time.FastForwardBy(base::Seconds(1));
      CHECK_EQ(profile.Theme(), "afterglow");
      CHECK_EQ(crescent::ColourCount(profile.Now()), count);
      CHECK(profile.Now().custom1 == look.custom1 && profile.Now().scheme() == look.scheme() && profile.Now().grain() == 7);
      CHECK(draft.Undo());
      CHECK_EQ(profile.Theme(), "lumen");
      CHECK(profile.Stored() == before) << profile.Stored();
    }
  }

  // Choosing a shade keeps the colours picked before as a dot, which gives them back.
  {
    ProfileThemePrefs profile;
    crescent::PickedColourMemory memory;
    CHECK(crescent::ChooseProfileTheme(&profile.prefs, Theme::kAfterglow));
    const size_t shades = crescent::ThemePresets(Theme::kAfterglow).size();
    CHECK(crescent::ChooseProfileColours(&profile.prefs, {PrismRGB(0x21, 0, 0), PrismRGB(0, 0x43, 0), PrismRGB(0, 0, 0x65)}));
    memory.Note(profile.Now());
    const auto picked = crescent::ProfileShadeDots(profile.Now(), memory.Find("afterglow"))[shades];
    CHECK(picked.kind == ShadeDotKind::kPicked && picked.selected);
    CHECK(crescent::ChooseProfileShade(&profile.prefs, crescent::ThemePresets(Theme::kAfterglow)[1].id));
    memory.Note(profile.Now());
    auto dots = crescent::ProfileShadeDots(profile.Now(), memory.Find("afterglow"));
    CHECK_EQ(dots.size(), shades + 2);
    CHECK(dots[shades].kind == ShadeDotKind::kPicked && !dots[shades].selected && dots[shades].colours == picked.colours);
    CHECK(crescent::PressOf(dots[shades]) == ShadeDotPress::kChoose);
    CHECK(dots.back().kind == ShadeDotKind::kAdd && dots[1].selected);
    CHECK(crescent::ChooseProfileColours(&profile.prefs, *memory.Find("afterglow")));
    CHECK_EQ(StoredText(profile.Stored(), "custom1"), "#210000");
    CHECK_EQ(StoredText(profile.Stored(), "custom2"), "#004300");
    CHECK_EQ(StoredText(profile.Stored(), "custom3"), "#000065");
    CHECK(!memory.Find("lumen"));  // for the theme they were picked on
  }

  // Writes keep what this version does not know, and other themes' entries.
  {
    ProfileThemePrefs profile;
    base::DictValue options;
    options.SetByDottedPath("afterglow.preset", "later-shade");
    options.SetByDottedPath("afterglow.texture", "later-weave");
    options.SetByDottedPath("afterglow.later", "kept");
    options.SetByDottedPath("lumen.custom1", "#010203");
    options.SetByDottedPath("lumen.later", "also");
    const base::DictValue lumen = options.FindDict("lumen")->Clone();
    profile.prefs.SetDict(crescent::kThemeOptionsPref, std::move(options));
    profile.prefs.SetString(crescent::kThemePref, "afterglow");
    auto kept = [&](const char* what) {
      CHECK_EQ(StoredText(profile.Stored(), "later"), "kept") << what;
      CHECK(*profile.prefs.GetDict(crescent::kThemeOptionsPref).FindDict("lumen") == lumen) << what;
    };
    CHECK(crescent::ChooseProfileScheme(&profile.prefs, 2));
    kept("scheme");
    CHECK_EQ(StoredText(profile.Stored(), "scheme"), "dark");
    CHECK_EQ(StoredText(profile.Stored(), "preset"), "later-shade");
    CHECK_EQ(StoredText(profile.Stored(), "texture"), "later-weave");
    CHECK(crescent::ChooseProfileColours(&profile.prefs, {PrismRGB(5, 5, 5), std::nullopt, std::nullopt}));
    kept("colours");
    CHECK_EQ(StoredText(profile.Stored(), "preset"), "later-shade");
    CHECK(crescent::ChooseProfileShade(&profile.prefs, "dusk"));  // the person's own choice replaces it
    kept("shade");
    CHECK_EQ(StoredText(profile.Stored(), "preset"), "dusk");
    CHECK(StoredText(profile.Stored(), "custom1").empty());
    CHECK(crescent::ChooseProfileTexture(&profile.prefs, 2));
    kept("texture");
    CHECK_EQ(StoredText(profile.Stored(), "texture"), "facets");

    // The Texture row.
    CHECK(crescent::ProfileTextureNames(profile.Now()) == (std::vector<std::u16string>{u"Theme's own", u"Smooth", u"Facets", u"Dots", u"Ripples"}));
    CHECK(crescent::ChooseProfileTexture(&profile.prefs, 4));
    CHECK(profile.Now().texture() == crescent::SidebarTexture::kRipples);
    CHECK_EQ(crescent::TextureChoiceIndex(profile.Now()), 4u);
    CHECK(crescent::ChooseProfileTexture(&profile.prefs, 0));
    CHECK(profile.Now().texture() == crescent::SidebarTexture::kTheme);
    CHECK(!crescent::ChooseProfileTexture(&profile.prefs, 5));
  }

  // A theme that is not on this computer keeps its entry through colours picked over it.
  {
    ProfileThemePrefs profile;
    base::DictValue options;
    options.SetByDottedPath("gone.rules", "afterglow");
    options.SetByDottedPath("gone.name", "Gone");
    options.SetByDottedPath("gone.preset", "its-own");
    options.SetByDottedPath("gone.later", "kept");
    profile.prefs.SetDict(crescent::kThemeOptionsPref, std::move(options));
    profile.prefs.SetString(crescent::kThemePref, "gone");
    CHECK(crescent::WriteThemeSettings(&profile.prefs,
                                       crescent::WithColours(profile.Now(), PrismRGB(0x11, 0x11, 0x11), std::nullopt, std::nullopt)));
    CHECK_EQ(profile.Theme(), "gone");
    CHECK_EQ(StoredText(profile.Stored(), "custom1"), "#111111");
    CHECK_EQ(StoredText(profile.Stored(), "rules"), "afterglow");
    CHECK_EQ(StoredText(profile.Stored(), "name"), "Gone");
    CHECK_EQ(StoredText(profile.Stored(), "preset"), "its-own");
    CHECK_EQ(StoredText(profile.Stored(), "later"), "kept");
    CHECK_EQ(profile.Stored().size(), 5u);
  }

  // A palette theme: a dot of one colour for each shade; Shuffle stays on it.
  {
    ProfileThemePrefs profile;
    CHECK(crescent::ChooseProfileTheme(&profile.prefs, palette->Ref()));
    const auto dots = crescent::ProfileShadeDots(profile.Now());
    const auto shades = crescent::ThemePresets(palette->Ref());
    CHECK(shades.size() > 1);
    CHECK_EQ(dots.size(), shades.size() + 1);
    for (size_t i = 0; i < shades.size(); ++i) CHECK(dots[i].kind == ShadeDotKind::kShade && dots[i].colours.size() == 1u);
    CHECK(dots.back().kind == ShadeDotKind::kAdd);
    crescent::ProfileLookDraft draft(&profile.prefs, base::DoNothing());
    draft.Shuffle(21);
    time.FastForwardBy(base::Seconds(1));
    CHECK_EQ(profile.Theme(), "slow-dusk");
    CHECK(profile.Now().custom1 && !profile.Now().custom2);
    CHECK(draft.Undo());
    CHECK(!profile.Now().custom1);
  }

  // The section is built again only where what it is made of changes.
  {
    ProfileThemePrefs profile;
    CHECK(crescent::ChooseProfileTheme(&profile.prefs, Theme::kAfterglow));
    CHECK(crescent::ChooseProfileColours(&profile.prefs, {PrismRGB(1, 2, 3), PrismRGB(4, 5, 6), std::nullopt}));
    auto shape = [](const crescent::ThemeSettings& look) { return crescent::ShapeOfThemeSection(look, true, true, true); };
    const crescent::ThemeSettings now = profile.Now();
    crescent::ThemeSettings next = now;
    next.chosen_grain = now.grain() + 1;
    next.chosen_glow = now.glow() + 1;
    next.custom1 = PrismRGB(7, 7, 7);
    CHECK(shape(next) == shape(now));
    CHECK(shape(crescent::ColoursForCount(now, 3)) != shape(now));
    CHECK(shape(crescent::WithShade(now, "dusk")) != shape(now));
    next = now;
    next.chosen_scheme = crescent::ThemeScheme::kLight;
    CHECK(shape(next) != shape(now));
    next = now;
    next.chosen_texture = crescent::SidebarTexture::kDots;
    CHECK(shape(next) != shape(now));
    next = now;
    next.prism_mode = crescent::AppearanceMode::kMono;
    CHECK(shape(next) != shape(now));
    next = now;
    next.theme = Theme::kEclipse;
    CHECK(shape(next) != shape(now));
    CHECK(crescent::ShapeOfThemeSection(now, false, true, true) != shape(now));
    CHECK(crescent::ShapeOfThemeSection(now, true, false, true) != shape(now));
  }

  // Arrow keys among cards (a short last line at the start) and dots (at the end); 11 of them, 9 to a line, put the last two under columns 8 and 9.
  CHECK_EQ(crescent::GridStep(0, 11, 9, 0, 1, true), 9);
  CHECK_EQ(crescent::GridStep(8, 11, 9, 0, 1, true), 10);
  CHECK_EQ(crescent::GridStep(7, 11, 9, 0, 1, true), 9);
  CHECK_EQ(crescent::GridStep(9, 11, 9, 0, -1, true), 7);
  CHECK_EQ(crescent::GridStep(10, 11, 9, 0, -1, true), 8);
  CHECK_EQ(crescent::GridStep(3, 6, 4, 0, 1, false), 5);
  CHECK_EQ(crescent::GridStep(5, 6, 4, 0, -1, false), 1);
  CHECK_EQ(crescent::GridStep(0, 6, 4, -1, 0, false), 0);
  CHECK_EQ(crescent::GridStep(3, 6, 4, 1, 0, false), 4);
  CHECK_EQ(crescent::GridStep(2, 6, 4, 0, -1, false), 2);
  CHECK_EQ(crescent::GridStep(4, 6, 4, 0, 1, false), 4);

  // Focus as the colours close: what opened them, else the selected dot, the selected card, "+".
  CHECK(crescent::FocusAfterColours(ThemeFocusTarget::kCustomCard) ==
        (std::vector<ThemeFocusTarget>{ThemeFocusTarget::kCustomCard, ThemeFocusTarget::kSelectedDot, ThemeFocusTarget::kSelectedCard,
                                       ThemeFocusTarget::kPlusDot}));
  CHECK(crescent::FocusAfterColours(ThemeFocusTarget::kPlusDot).front() == ThemeFocusTarget::kPlusDot);

  crescent::SetUserThemes({});
  std::cout << "PROFILE_THEME_EDITS_PASS\n";
}

// menus.toml in Settings > Shortcuts (crescent/menu_bar.h): a command with a new title is listed as "Done · Archive Tab" so it is still known, a command the menus take out
// of the command bar says so, and nothing else in the list changes. The commands are rows of the real catalog (kSettingsShortcutCommands), and the row's text is what
// MenuShortcutRow gives, which RenderShortcutRows in settings_view.cc draws.
void MenuNamesInShortcuts() {
  auto catalog_label = [](std::string_view name) {
    std::u16string label;
    for (const auto& item : crescent::kSettingsShortcutCommands) {
      if (item.name == name) label = std::u16string(item.label);
    }
    CHECK(!label.empty()) << "not in the shortcut catalog: " << name;
    return label;
  };
  const auto parsed = crescent::config::Parse(
      "[menu.tab.archive]\ntitle = \"Done\"\n[menu.site.toggle_blocking]\nhidden = true\n[menu.url.copy_clean]\ntitle = \"Share\"\nhidden = true\n"
      "[menu.tab.toggle_pin]\ntitle = \"" + base::UTF16ToUTF8(catalog_label("tab.toggle_pin")) + "\"\n");
  CHECK(parsed.ok);
  const crescent::config::MenusResolved menus = crescent::config::ResolveMenus(parsed.value, {});
  CHECK(menus.warnings.empty());
  const crescent::config::MenuNode* renamed = menus.OverrideOf("tab.archive");
  const crescent::config::MenuNode* hidden = menus.OverrideOf("site.toggle_blocking");
  const crescent::config::MenuNode* both = menus.OverrideOf("url.copy_clean");
  const crescent::config::MenuNode* same = menus.OverrideOf("tab.toggle_pin");
  CHECK(renamed && hidden && both && same && menus.OverrideOf("tab.new") == nullptr);
  const std::u16string archive = catalog_label("tab.archive");
  const std::u16string blocking = catalog_label("site.toggle_blocking");
  const std::u16string clean = catalog_label("url.copy_clean");
  CHECK(!archive.empty() && !blocking.empty() && !clean.empty());
  CHECK(crescent::MenuSettingsLabel(renamed, archive) == u"Done \u00b7 " + archive);
  CHECK(crescent::MenuSettingsLabel(nullptr, archive) == archive);
  CHECK(crescent::MenuSettingsLabel(hidden, blocking) == blocking);  // hidden, with no new title: the name stays
  CHECK(crescent::MenuSettingsLabel(both, clean) == u"Share \u00b7 " + clean);
  CHECK(!crescent::MenuHides(renamed) && crescent::MenuHides(hidden) && crescent::MenuHides(both) && !crescent::MenuHides(nullptr));
  CHECK(std::u16string(crescent::kMenuHiddenMark) == u"Hidden from the command bar");
  // The row itself: what is at the start and what is at the end.
  const crescent::MenuShortcutRowText plain = crescent::MenuShortcutRow(nullptr, archive, u"");
  CHECK(plain.label == archive && plain.trailing == u"Unassigned");
  const crescent::MenuShortcutRowText named = crescent::MenuShortcutRow(renamed, archive, u"Cmd+E \u00b7 Default");
  CHECK(named.label == u"Done \u00b7 " + archive && named.trailing == u"Cmd+E \u00b7 Default");
  const crescent::MenuShortcutRowText marked = crescent::MenuShortcutRow(hidden, blocking, u"");
  CHECK(marked.label == blocking && marked.trailing == std::u16string(crescent::kMenuHiddenMark) + u" \u00b7 Unassigned");
  const crescent::MenuShortcutRowText marked_keys = crescent::MenuShortcutRow(both, clean, u"Cmd+Shift+C \u00b7 Default");
  CHECK(marked_keys.label == u"Share \u00b7 " + clean && marked_keys.trailing == std::u16string(crescent::kMenuHiddenMark) + u" \u00b7 Cmd+Shift+C \u00b7 Default");
  // A new title that is the command's own name is shown once.
  const std::u16string pin = catalog_label("tab.toggle_pin");
  const crescent::MenuShortcutRowText once = crescent::MenuShortcutRow(same, pin, u"Cmd+D \u00b7 Default");
  CHECK(once.label == pin);
  std::cout << "MENU_NAMES_IN_SHORTCUTS_PASS\n";
}

// Settings > Shortcuts > Keybindings file, without its window: the page from a file the service read, the filter, the reload, and what Open in Editor refuses.
void KeybindingsFileTab() {
  const auto page_now = [](const crescent::ConfigService* from, bool only_changes) { return crescent::KeybindingsPageNow(from, only_changes, "14:02"); };
  namespace config = crescent::config;
  CHECK(!page_now(nullptr, false).message.empty());

  base::ScopedTempDir home;
  CHECK(home.CreateUniqueTempDir());
  const base::FilePath folder = home.GetPath().AppendASCII(".config").AppendASCII("crescent");
  const base::FilePath keys = folder.AppendASCII("keybindings.toml");
  CHECK(base::CreateDirectory(folder));
  crescent::ConfigServiceOptions options;
  options.config_folder = folder;
  options.home_folder = home.GetPath();
  options.may_save_themes = true;
  auto service = std::make_unique<crescent::ConfigService>(std::move(options));
  // Before the first read, nothing is said of the file.
  config::KeybindingsPage page = page_now(service.get(), false);
  CHECK(page.rows.empty() && !page.open_file && !page.open_folder && page.message == "Reading keybindings.toml\xE2\x80\xA6");
  service->Start();
  // As the tab does: the text is made only while somebody watches it.
  base::CallbackListSubscription watching = service->SubscribeToKeybindingsText(base::BindRepeating([] {}));
  const auto read = [&] {
    base::RunLoop loop;
    service->EnsureFolderExists(base::BindOnce([](base::OnceClosure done, bool) { std::move(done).Run(); }, loop.QuitClosure()));
    loop.Run();
  };
  read();
  page = page_now(service.get(), false);
  CHECK(page.open_folder && !page.open_file && page.rows.empty() && page.message == "No keybindings.toml yet. A change in the Shortcuts tab creates it.") << page.message;

  CHECK(base::WriteFile(keys, "[all]\n\"Mod+F9\" = \"page.find\"\n\"Mod+F\" = \"\"\n\"Mod+K\" = \"tabb.new\"\n"));
  read();
  page = page_now(service.get(), false);
#if BUILDFLAG(IS_POSIX)
  CHECK(page.heading == "~/.config/crescent/keybindings.toml \xC2\xB7 read 14:02") << page.heading;
#endif
  CHECK(page.rows.size() == 4 && page.open_file && page.show_file && page.filter && !page.open_folder && page.message.empty());
  CHECK(page.rows[1].note == "adds a key for Find in Page" && page.rows[1].mark == config::KeyLineMark::kNone);
  CHECK(page.rows[2].note == "was Find in Page" && page.rows[2].mark == config::KeyLineMark::kChanges);
  CHECK(page.rows[3].mark == config::KeyLineMark::kWarning);
  page = page_now(service.get(), /*only_changes=*/true);
  CHECK(page.rows.size() == 2 && page.rows[0].number == 3 && page.rows[1].number == 4);

  // The file changes under the page: a line above moves the others down, and a mistake is said first.
  CHECK(base::WriteFile(keys, "# mine\n[all]\n\"Mod+F\" = \"\"\n"));
  read();
  page = page_now(service.get(), true);
  CHECK(page.rows.size() == 1 && page.rows[0].number == 3);
  CHECK(base::WriteFile(keys, "[all]\n\"Mod+F\" = \n"));
  read();
  page = page_now(service.get(), false);
  CHECK(page.message.starts_with("line 2, column ") && page.message.ends_with("; the keys from the last version that could be read are still used")) << page.message;
  CHECK(page.rows.size() == 2 && page.rows[1].mark == config::KeyLineMark::kWarning);
  CHECK(base::DeleteFile(keys));
  read();
  CHECK(page_now(service.get(), false).open_folder);

  // Open in Editor: a document opens. A folder, a program and a file that has gone do not.
  const auto refusal = [](const base::FilePath& path) { return crescent::KeybindingsOpenRefusal(crescent::LookAtCommandPath(path, base::FilePath(), std::string())); };
  CHECK(!refusal(keys).empty());
  CHECK(!refusal(folder).empty());
  crescent::CommandPathFacts link;  // as Windows finds one
  link.exists = link.unfollowed_link = true;
  CHECK(crescent::KeybindingsOpenRefusal(link) == u"Not opened: keybindings.toml is a link. Open the file that it leads to.");
#if BUILDFLAG(IS_POSIX)
  const base::FilePath document = folder.AppendASCII("mine.toml"), program = folder.AppendASCII("mine.command");
  CHECK(base::WriteFile(document, "[all]\n") && base::WriteFile(program, "#!/bin/sh\n"));
  CHECK(base::CreateSymbolicLink(document, keys));
  CHECK(refusal(keys).empty()) << base::UTF16ToUTF8(refusal(keys));
  CHECK(base::DeleteFile(keys) && base::CreateSymbolicLink(program, keys));
  CHECK(!refusal(keys).empty());
#endif
  CHECK(crescent::PathForShow(home.GetPath().AppendASCII("a"), base::FilePath()) == home.GetPath().AppendASCII("a").AsUTF8Unsafe());
  std::cout << "KEYBINDINGS_FILE_TAB_PASS\n";
}

}  // namespace

int main(int argc, char** argv) {
  base::AtExitManager at_exit;
  base::CommandLine::Init(argc, argv);
  TestTimeouts::Initialize();
  // Save as Theme writes off the main thread; the colours' writes are timed.
  base::test::TaskEnvironment task_environment(base::test::TaskEnvironment::TimeSource::MOCK_TIME);
  crescent::LoadShippedThemesForTesting();  // the names, shades and defaults the browser reads at startup
  base::FilePath temporary;
  CHECK(base::GetTempDir(&temporary));
  CHECK(temporary.IsAbsolute());
  const auto original = temporary.AppendASCII("crescent-original");
  const auto chosen = temporary.AppendASCII("crescent-chosen folder");
  auto registry = base::MakeRefCounted<PrefRegistrySimple>();
  registry->RegisterFilePathPref("download", original);
  registry->RegisterFilePathPref("save", original);
  registry->RegisterBooleanPref("ask", false);
  registry->RegisterStringPref("name", "Original");
  registry->RegisterBooleanPref("default_name", true);
  registry->RegisterDictionaryPref(crescent::kWorkspaceRegistryPref);
  registry->RegisterIntegerPref(crescent::kNewDocumentProvider, 0);
  registry->RegisterStringPref(crescent::kConfluenceCreateURL, "");
  registry->RegisterBooleanPref(crescent::kAutomaticPiP, true);
  registry->RegisterBooleanPref(crescent::kSharedQuotes, true);
  registry->RegisterStringPref(crescent::kAppearanceModePref, crescent::kAppearanceSpectrum);
  for (const char* key : {crescent::kSoundEffects, crescent::kReorderHaptics, crescent::kFolderPreviews})
    registry->RegisterBooleanPref(key, false);
  registry->RegisterBooleanPref(crescent::kSidebarEdgeReveal, true);
  registry->RegisterBooleanPref(crescent::kPeekShiftClickPref, true);
  registry->RegisterBooleanPref(crescent::kPeekLeavingPinsPref, true);
  registry->RegisterBooleanPref(crescent::kPeekNewTabsPref, true);
  registry->RegisterBooleanPref(crescent::kQuickWindowPref, true);
  registry->RegisterListPref(crescent::kLinkRoutesPref);
  registry->RegisterBooleanPref(crescent::kTabSwitcherPref, true);
  registry->RegisterDictionaryPref(crescent::kShortcutOverrides);
  registry->RegisterBooleanPref(crescent::kShortcutOverridesMoved, false);
  registry->RegisterDictionaryPref("sites");
  registry->RegisterListPref("legacy_sites");
  registry->RegisterStringPref("secret", "test-secret");
  auto user = base::MakeRefCounted<InMemoryPrefStore>();
  auto managed = base::MakeRefCounted<InMemoryPrefStore>();
  PrefServiceFactory factory; factory.set_user_prefs(user); factory.set_managed_prefs(managed);
  auto prefs = factory.Create(registry.get());
  CHECK(crescent::SetDownloadAsk(prefs.get(), "download", "save", "ask"));
  for (const auto& input : {base::FilePath(), base::FilePath(FILE_PATH_LITERAL("relative")), original.AppendASCII("..").AppendASCII("bad")}) {
    CHECK(!crescent::SetDownloadLocation(prefs.get(), "download", "save", "ask", input));
    CHECK(prefs->GetBoolean("ask"));
    CHECK_EQ(prefs->GetFilePath("download"), prefs->GetFilePath("save"));
    CHECK_EQ(prefs->GetFilePath("download"), original);
  }
  for (const char* key : {"download", "save", "ask"}) {
    managed->SetValue(key, key == std::string_view("ask") ? base::Value(true) : base::Value("/policy"), 0);
    CHECK(!crescent::SetDownloadLocation(prefs.get(), "download", "save", "ask", chosen));
    CHECK(!crescent::SetDownloadAsk(prefs.get(), "download", "save", "ask"));
    CHECK_EQ(prefs->GetUserPrefValue("download"), nullptr);
    CHECK_EQ(prefs->GetUserPrefValue("save"), nullptr);
    managed->RemoveValue(key, 0);
  }
  CHECK(crescent::SetDownloadLocation(prefs.get(), "download", "save", "ask", chosen));
  CHECK_EQ(prefs->GetFilePath("download"), chosen); CHECK_EQ(prefs->GetFilePath("save"), chosen);
  CHECK(!prefs->GetBoolean("ask"));
  CHECK(crescent::SetDownloadAsk(prefs.get(), "download", "save", "ask"));
  CHECK_EQ(prefs->GetFilePath("download"), chosen);
  std::cout << "DOWNLOAD_LOCATION_ATOMIC_POLICY_PASS\n";
  base::DictValue spaces; CHECK(crescent::CreateSpace(spaces, u"Work"));
  prefs->SetDict(crescent::kWorkspaceRegistryPref, spaces.Clone());
  for (const auto& bad : {u"", u" \t ", u"bad\nname", u"\xD800"})
    CHECK(!crescent::SetProfileDisplayName(prefs.get(), "name", "default_name", bad));
  CHECK_EQ(prefs->GetString("name"), "Original"); CHECK(prefs->GetBoolean("default_name"));
  managed->SetValue("default_name", base::Value(true), 0);
  CHECK(!crescent::SetProfileDisplayName(prefs.get(), "name", "default_name", u"Renamed"));
  CHECK_EQ(prefs->GetString("name"), "Original"); managed->RemoveValue("default_name", 0);
  CHECK(crescent::SetProfileDisplayName(prefs.get(), "name", "default_name", u"  Work 😄  "));
  CHECK_EQ(prefs->GetString("name"), "Work 😄"); CHECK(!prefs->GetBoolean("default_name"));
  CHECK_EQ(prefs->GetDict(crescent::kWorkspaceRegistryPref), spaces);
  CHECK(crescent::SettingsSpaceCount(prefs.get()) == 2u);
  prefs->SetDict(crescent::kWorkspaceRegistryPref, base::DictValue());
  // A Profile with no Spaces (its last Space was deleted while another Profile kept its own) counts none and is listed "Not used".
  CHECK(crescent::SettingsSpaceCount(prefs.get()) == 0u);
  CHECK(crescent::SpaceCountLabel(0) == u"Not used" && crescent::SpaceCountLabel(1) == u"1 Space" && crescent::SpaceCountLabel(3) == u"3 Spaces");
  user->SetValue(crescent::kWorkspaceRegistryPref, base::Value("corrupt"), 0);
  CHECK(!crescent::SettingsSpaceCount(prefs.get()));
  std::cout << "PROFILE_LABEL_IDENTITY_AND_SPACE_COUNT_PASS\n";

  PrefServiceFactory second_factory;
  second_factory.set_user_prefs(base::MakeRefCounted<InMemoryPrefStore>());
  auto second = second_factory.Create(registry.get());
  int notifications = 0;
  const auto changed = base::BindRepeating([](int* count) { ++*count; }, &notifications);
  crescent::SettingsPrefObservations observations;
  observations.Observe(prefs.get(), {"download", "ask", crescent::kWorkspaceRegistryPref}, changed);
  observations.Observe(second.get(), {"name", crescent::kWorkspaceRegistryPref}, changed);
  // Reobserving a loaded Profile must not duplicate callbacks.
  observations.Observe(second.get(), {"name", crescent::kWorkspaceRegistryPref}, changed);
  second->SetDict(crescent::kWorkspaceRegistryPref, spaces.Clone());
  CHECK_EQ(notifications, 1);
  CHECK(crescent::SettingsSpaceCount(second.get()) == 2u);
  prefs->SetFilePath("download", original);
  CHECK_EQ(notifications, 2);
  second->SetString("name", "Other loaded Profile");
  CHECK_EQ(notifications, 3);
  observations.Remove(second.get());
  second->SetString("name", "No longer observed");
  CHECK_EQ(notifications, 3);
  second.reset();  // Detach before source destruction, as ProfileObserver does.
  observations.Clear();
  prefs->SetBoolean("ask", false);
  CHECK_EQ(notifications, 3);
  std::cout << "SETTINGS_MULTI_PROFILE_OBSERVATION_LIFECYCLE_PASS\n";
  CHECK(!crescent::DocumentCreationURL(prefs.get()).is_valid());
  prefs->SetInteger(crescent::kNewDocumentProvider, 1);
  for (const char* invalid : {"", "javascript:alert(1)", "http://example.test/create", "https://user:password@example.test/create"}) {
    prefs->SetString(crescent::kConfluenceCreateURL, invalid);
    CHECK(!crescent::DocumentCreationURL(prefs.get()).is_valid());
  }
  prefs->SetString(crescent::kConfluenceCreateURL, "https://workspace.example.test/wiki/create");
  CHECK_EQ(crescent::DocumentCreationURL(prefs.get()).host(), "workspace.example.test");
  for (int provider : {2,3,4}) {
    prefs->SetInteger(crescent::kNewDocumentProvider, provider);
    CHECK(crescent::IsDocumentCreationURL(crescent::DocumentCreationURL(prefs.get())));
  }
  prefs->SetInteger(crescent::kNewDocumentProvider, 999);
  CHECK(!crescent::DocumentCreationURL(prefs.get()).is_valid());
  base::DictValue sites; sites.Set("fixture.test", "timestamp");
  prefs->SetDict("sites", sites.Clone());
  base::ListValue legacy; legacy.Append("fixture.test");
  prefs->SetList("legacy_sites", legacy.Clone());
  managed->SetValue("legacy_sites", base::Value(legacy.Clone()), 0);
  CHECK(!crescent::ResetTranslatedSitePrompts(prefs.get(), "sites", "legacy_sites"));
  CHECK_EQ(prefs->GetDict("sites"), sites);
  managed->RemoveValue("legacy_sites", 0);
  CHECK(crescent::ResetTranslatedSitePrompts(prefs.get(), "sites", "legacy_sites"));
  CHECK(prefs->GetDict("sites").empty()); CHECK(prefs->GetList("legacy_sites").empty());
  CHECK_EQ(prefs->GetString("secret"), "test-secret");
  const auto exported = crescent::ExportOrganizationSettings(prefs.get());
  CHECK(!exported.contains("secret")); CHECK(!exported.contains(crescent::kConfluenceCreateURL));
  CHECK(exported.contains(crescent::kWorkspaceRegistryPref));
  // The appearance and sidebar settings settings.toml can set are exported as the Profile's own stored value, and not at all while it has none.
  CHECK(!exported.contains(crescent::kSidebarEdgeReveal));
  prefs->SetBoolean(crescent::kSidebarEdgeReveal, false);
  CHECK(crescent::ExportOrganizationSettings(prefs.get()).contains(crescent::kSidebarEdgeReveal));
  prefs->ClearPref(crescent::kSidebarEdgeReveal);
  // Peek (crescent/peek.h): both settings on by default. settings.toml can set them (PR 4), so they are exported as the Profile's own value, and not at all
  // while it has none.
  CHECK(prefs->GetBoolean(crescent::kPeekShiftClickPref));
  CHECK(prefs->GetBoolean(crescent::kPeekLeavingPinsPref));
  CHECK(!exported.contains(crescent::kPeekShiftClickPref));
  CHECK(!exported.contains(crescent::kPeekLeavingPinsPref));
  prefs->SetBoolean(crescent::kPeekShiftClickPref, true);
  prefs->SetBoolean(crescent::kPeekLeavingPinsPref, false);
  CHECK(crescent::ExportOrganizationSettings(prefs.get()).contains(crescent::kPeekShiftClickPref));
  CHECK(crescent::ExportOrganizationSettings(prefs.get()).contains(crescent::kPeekLeavingPinsPref));
  prefs->ClearPref(crescent::kPeekShiftClickPref);
  prefs->ClearPref(crescent::kPeekLeavingPinsPref);
  // The recent-tab switcher (crescent/tab_switcher.h): on by default, exported.
  CHECK(prefs->GetBoolean(crescent::kTabSwitcherPref));
  CHECK(exported.contains(crescent::kTabSwitcherPref));
  // Quick Window (crescent/quick_window.h): on by default; exported as the Profile's own value once it has one.
  CHECK(prefs->GetBoolean(crescent::kQuickWindowPref));
  CHECK(!exported.contains(crescent::kQuickWindowPref));
  prefs->SetBoolean(crescent::kQuickWindowPref, false);
  CHECK(crescent::ExportOrganizationSettings(prefs.get()).contains(crescent::kQuickWindowPref));
  prefs->ClearPref(crescent::kQuickWindowPref);
  // Link routing rules (crescent/link_routing.h): none by default, exported.
  CHECK(prefs->GetList(crescent::kLinkRoutesPref).empty());
  CHECK(exported.contains(crescent::kLinkRoutesPref));
  // Prism colour mode: Spectrum by default, user-writable, managed wins,
  // corrupt values read as Spectrum, and the mode is part of the export.
  CHECK(!exported.contains(crescent::kAppearanceModePref));  // none of its own yet (the default is not the Profile's)
  CHECK(crescent::ReadAppearanceMode(prefs.get()) == crescent::AppearanceMode::kSpectrum);
  CHECK(crescent::WriteAppearanceMode(prefs.get(), crescent::AppearanceMode::kMono));
  CHECK_EQ(prefs->GetString(crescent::kAppearanceModePref), "mono");
  CHECK(crescent::ReadAppearanceMode(prefs.get()) == crescent::AppearanceMode::kMono);
  managed->SetValue(crescent::kAppearanceModePref, base::Value("spectrum"), 0);
  CHECK(!crescent::WriteAppearanceMode(prefs.get(), crescent::AppearanceMode::kMono));
  CHECK(crescent::ReadAppearanceMode(prefs.get()) == crescent::AppearanceMode::kSpectrum);
  managed->RemoveValue(crescent::kAppearanceModePref, 0);
  user->SetValue(crescent::kAppearanceModePref, base::Value(7), 0);
  CHECK(crescent::ReadAppearanceMode(prefs.get()) == crescent::AppearanceMode::kSpectrum);
  CHECK(crescent::AppearanceAccent(crescent::AppearanceMode::kSpectrum) == crescent::prism::kSpectrumAccent);
  CHECK(crescent::AppearanceAccent(crescent::AppearanceMode::kMono, 0xFF112233u) == crescent::prism::kMonoAccent);
  CHECK(crescent::AppearanceAccent(crescent::AppearanceMode::kSpectrum, 0xFF112233u) == 0xFF112233u);
  prefs->SetString(crescent::kAppearanceModePref, "spectrum");
  CHECK(crescent::ExportOrganizationSettings(prefs.get()).contains(crescent::kAppearanceModePref));  // once the Profile has its own, it is exported
  std::cout << "PRISM_APPEARANCE_MODE_PREFERENCE_PASS\n";
  CHECK(crescent::AutomaticPiPEnabled(prefs.get()));
  prefs->SetBoolean(crescent::kAutomaticPiP, false);
  CHECK(!crescent::AutomaticPiPEnabled(prefs.get()));
  managed->SetValue(crescent::kAutomaticPiP, base::Value(true), 0);
  CHECK(crescent::AutomaticPiPEnabled(prefs.get()));
  managed->RemoveValue(crescent::kAutomaticPiP, 0);
  CHECK(!crescent::AutomaticPiPEnabled(prefs.get()));
  user->SetValue(crescent::kAutomaticPiP, base::Value("corrupt"), 0);
  CHECK(!crescent::AutomaticPiPEnabled(prefs.get()));
  prefs->SetBoolean(crescent::kAutomaticPiP, false);
  std::cout << "AUTOMATIC_PIP_PREFERENCE_AND_POLICY_PASS\n";
  CHECK(crescent::SharedQuotesEnabled(prefs.get()));
  prefs->SetBoolean(crescent::kSharedQuotes, false);
  CHECK(!crescent::SharedQuotesEnabled(prefs.get()));
  managed->SetValue(crescent::kSharedQuotes, base::Value(true), 0);
  CHECK(crescent::SharedQuotesEnabled(prefs.get()));
  CHECK(!crescent::WritableSetting(prefs.get(), crescent::kSharedQuotes, base::Value::Type::BOOLEAN));
  managed->RemoveValue(crescent::kSharedQuotes, 0);
  CHECK(!crescent::SharedQuotesEnabled(prefs.get()));
  user->SetValue(crescent::kSharedQuotes, base::Value("corrupt"), 0);
  CHECK(!crescent::SharedQuotesEnabled(prefs.get()));
  prefs->SetBoolean(crescent::kSharedQuotes, false);
  std::cout << "SHARED_QUOTES_PREFERENCE_POLICY_AND_CORRUPTION_PASS\n";
  for (const char* key : {crescent::kSoundEffects, crescent::kReorderHaptics, crescent::kFolderPreviews}) {
    CHECK(!crescent::LocalFeatureEnabled(prefs.get(), key));
    prefs->SetBoolean(key, true); CHECK(crescent::LocalFeatureEnabled(prefs.get(), key));
    managed->SetValue(key, base::Value(false), 0);
    CHECK(!crescent::LocalFeatureEnabled(prefs.get(), key));
    CHECK(!crescent::WritableSetting(prefs.get(), key, base::Value::Type::BOOLEAN));
    managed->RemoveValue(key, 0); CHECK(crescent::LocalFeatureEnabled(prefs.get(), key));
    user->SetValue(key, base::Value("corrupt"), 0); CHECK(!crescent::LocalFeatureEnabled(prefs.get(), key));
  }
  // The floating sidebar's edge is on unless turned off; policy wins and a
  // corrupt value turns it off.
  {
    const char* key = crescent::kSidebarEdgeReveal;
    CHECK(crescent::LocalFeatureEnabled(prefs.get(), key));
    prefs->SetBoolean(key, false); CHECK(!crescent::LocalFeatureEnabled(prefs.get(), key));
    managed->SetValue(key, base::Value(true), 0);
    CHECK(crescent::LocalFeatureEnabled(prefs.get(), key));
    CHECK(!crescent::WritableSetting(prefs.get(), key, base::Value::Type::BOOLEAN));
    managed->RemoveValue(key, 0); CHECK(!crescent::LocalFeatureEnabled(prefs.get(), key));
    user->SetValue(key, base::Value("corrupt"), 0); CHECK(!crescent::LocalFeatureEnabled(prefs.get(), key));
    prefs->ClearPref(key); CHECK(crescent::LocalFeatureEnabled(prefs.get(), key));
    std::cout << "SIDEBAR_EDGE_REVEAL_PREFERENCE_PASS\n";
  }
  prefs->SetBoolean(crescent::kSoundEffects, true);
  prefs->SetBoolean(crescent::kReorderHaptics, true);
  auto feedback = crescent::InteractionFeedbackOptions(prefs.get(), false);
  CHECK(feedback.first && !feedback.second);
  feedback = crescent::InteractionFeedbackOptions(prefs.get(), true);
  CHECK(!feedback.first && feedback.second);
  prefs->SetBoolean(crescent::kSoundEffects, false);
  prefs->SetBoolean(crescent::kReorderHaptics, false);
  for (bool reorder : {true, false}) {
    feedback = crescent::InteractionFeedbackOptions(prefs.get(), reorder);
    CHECK(!feedback.first && !feedback.second);
  }
  std::cout << "INTERACTION_FEEDBACK_POLICY_PASS\n";
  std::cout << "DOCUMENT_PROVIDER_VALIDATION_AND_TRANSLATION_RESET_EXPORT_PRIVACY_PASS\n";
  CHECK(crescent::ParseProfileSpaceCount("{}") == 0u);
  CHECK(crescent::ParseProfileSpaceCount(R"({"crescent":{"workspace_registry":{}}})") == 0u);
  // A Profile whose last Space was deleted keeps the id of that Space (its Archive's pages are under it); one that never had a Space, or has one, or cannot be read, has nothing to list.
  CHECK(crescent::ParseRemovedSpaceOfEmptyProfile(R"({"crescent":{"removed_space":"abc","spaces_removed":true,"workspace_registry":{}}})") == "abc");
  CHECK(crescent::ParseRemovedSpaceOfEmptyProfile(R"({"crescent":{"removed_space":"abc"}})") == "abc");
  CHECK(crescent::ParseRemovedSpaceOfEmptyProfile("{}").empty() && crescent::ParseRemovedSpaceOfEmptyProfile("invalid json").empty());
  CHECK(crescent::ParseRemovedSpaceOfEmptyProfile(R"({"crescent":{"removed_space":"","workspace_registry":{}}})").empty());
  CHECK(crescent::ParseRemovedSpaceOfEmptyProfile(R"({"crescent":{"removed_space":"abc","workspace_registry":[]}})").empty());  // not readable
  CHECK(crescent::ParseRemovedSpaceOfEmptyProfile(R"({"crescent":{"removed_space":7,"workspace_registry":{}}})").empty());
  CHECK(!crescent::ParseProfileSpaceCount("invalid json"));
  CHECK(!crescent::ParseProfileSpaceCount(R"({"crescent":"corrupt"})"));
  CHECK(!crescent::ParseProfileSpaceCount(R"({"crescent":{"workspace_registry":[]}})"));
  CHECK(!crescent::ParseProfileSpaceCount(R"({"crescent":{"workspace_registry":{"version":999,"spaces":[]}}})"));
  base::ScopedTempDir directory; CHECK(directory.CreateUniqueTempDir());
  CHECK(!crescent::ReadProfileSpaceCount(directory.GetPath()));
  CHECK(base::WriteFile(directory.GetPath().AppendASCII("Preferences"), R"({"crescent":{"workspace_registry":{"version":1,"spaces":[{"id":"7b8a70f7-f788-4ab1-a683-eb16b9f14e13","name":"Home"},{"id":"62cbcd36-2305-4b81-bfac-493c60ce7f3b","name":"Work"}]}}})"));
  CHECK(crescent::ReadProfileSpaceCount(directory.GetPath()) == 2u);
  std::cout << "UNLOADED_PROFILE_COUNT_READ_AND_CORRUPTION_GUARDS_PASS\n";
  const ui::Accelerator pin(ui::VKEY_D, ui::EF_PLATFORM_ACCELERATOR);
  const ui::Accelerator copy(ui::VKEY_C, ui::EF_PLATFORM_ACCELERATOR | ui::EF_SHIFT_DOWN);
  const ui::Accelerator custom(ui::VKEY_Y, ui::EF_PLATFORM_ACCELERATOR | ui::EF_SHIFT_DOWN);
  for (const auto& key : {pin, copy, custom, ui::Accelerator(ui::VKEY_F13, 0),
                        ui::Accelerator(ui::VKEY_OEM_PLUS, ui::EF_PLATFORM_ACCELERATOR)})
    CHECK(crescent::ParseShortcut(crescent::FormatShortcut(key)) == key);
  CHECK(crescent::ParseShortcut(u"Control Shift K") == ui::Accelerator(ui::VKEY_K, ui::EF_CONTROL_DOWN | ui::EF_SHIFT_DOWN));
  for (const auto* bad : {u"", u"A", u"Shift+A", u"Ctrl+Alt+Delete", u"Ctrl+UnknownKey", u"Ctrl+F99"})
    CHECK(!crescent::ParseShortcut(bad));
  // The choices earlier versions of Settings saved: read and applied until they move into keybindings.toml (file_keybindings_smoke).
  const auto forget = [&prefs] { prefs->ClearPref(crescent::kShortcutOverrides); };
  const auto save = [&prefs](int command, std::optional<ui::Accelerator> key,
                             crescent::ShortcutPriority priority = crescent::ShortcutPriority::kBrowser) {
    crescent::SetShortcutOverrideForTesting(prefs.get(), command, key, priority);
  };
  CHECK(crescent::ReadShortcutOverrides(prefs.get())->empty());
  save(IDC_WINDOW_PIN_TAB, custom);
  auto overrides = crescent::ReadShortcutOverrides(prefs.get()); CHECK(overrides);
  CHECK(crescent::ResolveShortcut(*overrides, custom, std::nullopt).command == IDC_WINDOW_PIN_TAB);
  CHECK(!crescent::ResolveShortcut(*overrides, pin, IDC_WINDOW_PIN_TAB).command);
  CHECK(crescent::ResolveShortcut(*overrides, copy, crescent::kCopyCleanURLCommand).command == crescent::kCopyCleanURLCommand);
  forget();
  base::DictValue future; future.Set("version", 3);
  prefs->SetDict(crescent::kShortcutOverrides, future.Clone());
  CHECK(!crescent::ReadShortcutOverrides(prefs.get()));
  forget();
  user->SetValue(crescent::kShortcutOverrides, base::Value("corrupt"), 0);
  CHECK(!crescent::ReadShortcutOverrides(prefs.get()));
  forget();
  for (const auto& [code, flags] : std::vector<std::pair<int,int>>{
      {-1, ui::EF_PLATFORM_ACCELERATOR}, {65536, ui::EF_PLATFORM_ACCELERATOR},
      {ui::VKEY_D, 1 << 30}, {0, ui::EF_PLATFORM_ACCELERATOR}}) {
    base::DictValue invalid;
    invalid.Set("version", 1);
    base::DictValue item;
    item.Set("key", code); item.Set("modifiers", flags); item.Set("browserPriority", false);
    invalid.EnsureDict("bindings")->Set(base::NumberToString(IDC_WINDOW_PIN_TAB), std::move(item));
    prefs->SetDict(crescent::kShortcutOverrides, std::move(invalid));
    // The entry is left out; the rest of the choices would still be read.
    CHECK(crescent::ReadShortcutOverrides(prefs.get()) && crescent::ReadShortcutOverrides(prefs.get())->empty());
    forget();
  }
  save(IDC_WINDOW_PIN_TAB, custom, crescent::ShortcutPriority::kBoth);
  overrides = crescent::ReadShortcutOverrides(prefs.get()); CHECK(overrides);
  CHECK(overrides->front().priority == crescent::ShortcutPriority::kBoth);
  auto released = custom; released.set_key_state(ui::Accelerator::KeyState::RELEASED);
  CHECK(!crescent::ResolveShortcut(*overrides, released, std::nullopt).customized);
  // Once moved, the saved choices are no longer read: keybindings.toml says what a key does.
  prefs->SetBoolean(crescent::kShortcutOverridesMoved, true);
  CHECK(crescent::ReadShortcutOverrides(prefs.get())->empty());
  CHECK(!crescent::SavedShortcutPriority(prefs.get(), IDC_WINDOW_PIN_TAB));
  prefs->ClearPref(crescent::kShortcutOverridesMoved);
  forget();
  std::cout << "SHORTCUT_SAVED_CHOICES_READ_AND_DISPATCH_PASS\n";
  {
    // What labels and shortcut bubbles show: the key that runs the command now.
    const ui::Accelerator alias(ui::VKEY_D, ui::EF_PLATFORM_ACCELERATOR | ui::EF_ALT_DOWN);
    using crescent::EffectiveShortcut;
    const std::vector<crescent::ShortcutOverride> none;
    CHECK(EffectiveShortcut(none, IDC_WINDOW_PIN_TAB, {pin, alias}) == pin);
    CHECK(!EffectiveShortcut(none, IDC_WINDOW_PIN_TAB, {}));
    // A remap shows at once; an unbound command shows no key, whatever its default.
    save(IDC_WINDOW_PIN_TAB, custom);
    CHECK(EffectiveShortcut(*crescent::ReadShortcutOverrides(prefs.get()), IDC_WINDOW_PIN_TAB, {pin, alias}) == custom);
    save(IDC_WINDOW_PIN_TAB, std::nullopt);
    CHECK(!EffectiveShortcut(*crescent::ReadShortcutOverrides(prefs.get()), IDC_WINDOW_PIN_TAB, {pin, alias}));
    // A default another command has taken is not shown for the command that lost
    // it; its next default still is. The same rule as ResolveShortcut's dispatch.
    save(crescent::kNewDocumentCommand, pin);
    auto taken = *crescent::ReadShortcutOverrides(prefs.get());
    std::erase_if(taken, [](const auto& item) { return item.command == IDC_WINDOW_PIN_TAB; });
    CHECK(EffectiveShortcut(taken, IDC_WINDOW_PIN_TAB, {pin, alias}) == alias);
    CHECK(!EffectiveShortcut(taken, IDC_WINDOW_PIN_TAB, {pin}));
    CHECK(EffectiveShortcut(taken, crescent::kNewDocumentCommand, {}) == pin);
    for (int command : {IDC_WINDOW_PIN_TAB, int{crescent::kNewDocumentCommand}, int{crescent::kCopyCleanURLCommand}}) {
      for (const auto& key : {pin, alias, custom, copy}) {
        const auto shown = EffectiveShortcut(taken, command, {key});
        if (shown) CHECK(crescent::ResolveShortcut(taken, *shown, shown == key ? std::make_optional(command) : std::nullopt).command == command);
      }
    }
    forget();
    std::cout << "SHORTCUT_EFFECTIVE_BINDING_PASS\n";
  }
  {
    // Version 1 stored a boolean. It reads as browser or website.
    base::DictValue v1;
    v1.Set("version", 1);
    auto* bindings = v1.EnsureDict("bindings");
    base::DictValue browser;
    browser.Set("key", static_cast<int>(custom.key_code()));
    browser.Set("modifiers", custom.modifiers());
    browser.Set("browserPriority", true);
    bindings->Set(base::NumberToString(IDC_WINDOW_PIN_TAB), std::move(browser));
    base::DictValue website;
    website.Set("key", 0);
    website.Set("modifiers", 0);
    website.Set("browserPriority", false);
    bindings->Set(base::NumberToString(crescent::kNewDocumentCommand), std::move(website));
    prefs->SetDict(crescent::kShortcutOverrides, std::move(v1));
    CHECK(crescent::SavedShortcutPriority(prefs.get(), IDC_WINDOW_PIN_TAB) == crescent::ShortcutPriority::kBrowser);
    CHECK(crescent::SavedShortcutPriority(prefs.get(), crescent::kNewDocumentCommand) == crescent::ShortcutPriority::kWebsite);
    CHECK(!crescent::SavedShortcutPriority(prefs.get(), IDC_FIND));
    forget();
    save(IDC_FIND, std::nullopt, crescent::ShortcutPriority::kBoth);
    CHECK(crescent::SavedShortcutPriority(prefs.get(), IDC_FIND) == crescent::ShortcutPriority::kBoth);
    // Version 2 with an unknown priority, or a version 1 boolean, is unreadable: that entry is left out.
    for (const char* bad : {"page", ""}) {
      auto broken = prefs->GetDict(crescent::kShortcutOverrides).Clone();
      broken.FindDict("bindings")->FindDict(base::NumberToString(IDC_FIND))->Set("priority", bad);
      prefs->SetDict(crescent::kShortcutOverrides, std::move(broken));
      CHECK(crescent::ReadShortcutOverrides(prefs.get()) && crescent::ReadShortcutOverrides(prefs.get())->empty());
    }
    auto mixed = prefs->GetDict(crescent::kShortcutOverrides).Clone();
    auto* find = mixed.FindDict("bindings")->FindDict(base::NumberToString(IDC_FIND));
    find->Remove("priority");
    find->Set("browserPriority", true);
    prefs->SetDict(crescent::kShortcutOverrides, std::move(mixed));
    CHECK(crescent::ReadShortcutOverrides(prefs.get()) && crescent::ReadShortcutOverrides(prefs.get())->empty());
    // Find and Print use both; the sidebar toggle no longer does (Docs and Figma keep Cmd+S otherwise): it and Pin are browser first by default, and page-level commands keep
    // the rule they had. (The registry smoke ties the rest of the list to the registry table.)
    CHECK(crescent::DefaultsToUseBoth(IDC_FIND) && crescent::DefaultsToUseBoth(IDC_PRINT) && !crescent::DefaultsToUseBoth(crescent::kToggleSidebarCommand));
    CHECK(crescent::DefaultsToBrowserFirst(IDC_WINDOW_PIN_TAB) && crescent::DefaultsToBrowserFirst(crescent::kToggleSidebarCommand));
    CHECK(!crescent::DefaultsToBrowserFirst(IDC_FIND) && !crescent::DefaultsToBrowserFirst(IDC_SAVE_PAGE) && !crescent::DefaultsToBrowserFirst(IDC_RELOAD) &&
          !crescent::DefaultsToBrowserFirst(IDC_ZOOM_PLUS) && !crescent::DefaultsToBrowserFirst(IDC_DEV_TOOLS));
    CHECK(!crescent::DefaultsToUseBoth(IDC_CLOSE_TAB) && !crescent::DefaultsToUseBoth(IDC_NEW_TAB));
    // Whether the key `pressed` is the browser's before the page sees it, as BrowserCommandController decides it: the command the key runs under the saved choices
    // (none: it is the page's), then that command's saved choice or default. `shipped` is the command the shipped tables give the key.
    const auto reserved = [&prefs](const ui::Accelerator& pressed, std::optional<int> shipped) {
      const auto saved = crescent::ReadShortcutOverrides(prefs.get());
      const auto command = crescent::ResolveShortcut(saved ? *saved : std::vector<crescent::ShortcutOverride>(), pressed, shipped).command;
      if (!command) return false;
      return crescent::ReservedByChoiceOrDefault(crescent::SavedShortcutPriority(prefs.get(), *command), crescent::DefaultsToUseBoth(*command),
                                                 crescent::DefaultsToBrowserFirst(*command), /*devtools_focused=*/false, /*can_run=*/true).value_or(false);
    };
    const ui::Accelerator sidebar(ui::VKEY_S, ui::EF_PLATFORM_ACCELERATOR);
    const ui::Accelerator find_key(ui::VKEY_F, ui::EF_PLATFORM_ACCELERATOR);
    const ui::Accelerator pin_moved(ui::VKEY_P, ui::EF_PLATFORM_ACCELERATOR | ui::EF_SHIFT_DOWN);
    forget();
    CHECK(reserved(pin, IDC_WINDOW_PIN_TAB));                          // Cmd+D is Pin's, not Sheets'
    CHECK(reserved(sidebar, crescent::kToggleSidebarCommand));         // Cmd+S is the sidebar's, not Docs'
    CHECK(!reserved(find_key, IDC_FIND));                                  // Find is use both: the page first
    // Pin saved by an older build with only its key rebound (it wrote the then-default, Website first, down with the key): the old default is not a choice, so Pin
    // stays browser first on its new key. The sidebar toggle likewise (its old default was Use both). A priority that is not the old default is a real choice.
    save(IDC_WINDOW_PIN_TAB, pin_moved, crescent::ShortcutPriority::kWebsite);
    CHECK(crescent::SavedShortcutPriority(prefs.get(), IDC_WINDOW_PIN_TAB) == crescent::ShortcutPriority::kBrowser);
    CHECK(reserved(pin_moved, std::nullopt));
    CHECK(!reserved(pin, IDC_WINDOW_PIN_TAB));                         // the reservation moved with the key: Cmd+D runs nothing now, so it is the page's
    forget();
    save(crescent::kToggleSidebarCommand, std::nullopt, crescent::ShortcutPriority::kBoth);
    CHECK(crescent::SavedShortcutPriority(prefs.get(), crescent::kToggleSidebarCommand) == crescent::ShortcutPriority::kBrowser);
    forget();
    save(IDC_WINDOW_PIN_TAB, pin_moved, crescent::ShortcutPriority::kBoth);  // a real choice: Use both
    CHECK(crescent::SavedShortcutPriority(prefs.get(), IDC_WINDOW_PIN_TAB) == crescent::ShortcutPriority::kBoth);
    CHECK(!reserved(pin_moved, std::nullopt));
    forget();
    save(crescent::kToggleSidebarCommand, std::nullopt, crescent::ShortcutPriority::kWebsite);  // a real choice: Website first, Cmd+S is the page's again
    CHECK(crescent::SavedShortcutPriority(prefs.get(), crescent::kToggleSidebarCommand) == crescent::ShortcutPriority::kWebsite);
    CHECK(!reserved(sidebar, crescent::kToggleSidebarCommand));
    forget();
  }
  std::cout << "SHORTCUT_PRIORITY_MIGRATION_PASS\n";
  {
    // Settings › General and the welcome page: the default-browser row.
    using crescent::DefaultBrowserAccess;
    using crescent::DefaultBrowserAsk;
    using crescent::DefaultBrowserCheck;
    using crescent::DefaultBrowserSystem;
    const auto describe = [](DefaultBrowserCheck check, DefaultBrowserAccess access,
                             DefaultBrowserAsk ask, DefaultBrowserSystem system) {
      return crescent::DescribeDefaultBrowser(check, access, ask, system);
    };
    constexpr DefaultBrowserSystem kSystems[] = {DefaultBrowserSystem::kMac,
        DefaultBrowserSystem::kWindows, DefaultBrowserSystem::kLinux, DefaultBrowserSystem::kOther};
    for (auto system : kSystems) {
      // Checking and default never offer Make Default, whatever the access.
      for (auto access : {DefaultBrowserAccess::kAllowed, DefaultBrowserAccess::kManagedOff,
                          DefaultBrowserAccess::kNotAllowed}) {
        CHECK(!describe(DefaultBrowserCheck::kChecking, access, DefaultBrowserAsk::kNone, system).offer);
        const auto is_default = describe(DefaultBrowserCheck::kDefault, access, DefaultBrowserAsk::kWaiting, system);
        CHECK(!is_default.offer && is_default.title == u"Crescent is your default browser");
      }
      // A policy or the system keeps the choice: no button, and say where.
      const auto by_policy = describe(DefaultBrowserCheck::kNotDefault, DefaultBrowserAccess::kManagedOff,
                                    DefaultBrowserAsk::kNone, system);
      CHECK(!by_policy.offer && by_policy.detail == u"Your organization manages the default browser.");
      const auto not_allowed = describe(DefaultBrowserCheck::kUnknown, DefaultBrowserAccess::kNotAllowed,
                                        DefaultBrowserAsk::kWaiting, system);
      CHECK(!not_allowed.offer && not_allowed.detail == crescent::DefaultBrowserWhereToChoose(system));
      CHECK(not_allowed.title == u"Crescent couldn’t check your default browser");
      // Allowed: offered before, during and after a request.
      for (auto check : {DefaultBrowserCheck::kNotDefault, DefaultBrowserCheck::kOtherInstall,
                         DefaultBrowserCheck::kUnknown}) {
        const auto before = describe(check, DefaultBrowserAccess::kAllowed, DefaultBrowserAsk::kNone, system);
        const auto waiting = describe(check, DefaultBrowserAccess::kAllowed, DefaultBrowserAsk::kWaiting, system);
        const auto unchanged = describe(check, DefaultBrowserAccess::kAllowed, DefaultBrowserAsk::kUnchanged, system);
        CHECK(before.offer && waiting.offer && unchanged.offer);
        CHECK(before.detail == crescent::DefaultBrowserHowItAsks(system));
        CHECK(waiting.detail == crescent::DefaultBrowserWaitingText(system, crescent::DefaultBrowserSurface::kSettings));
        CHECK(unchanged.detail == u"Your default browser didn’t change.");
        CHECK(before.title == waiting.title && waiting.title == unchanged.title);
      }
      CHECK(describe(DefaultBrowserCheck::kOtherInstall, DefaultBrowserAccess::kAllowed,
                     DefaultBrowserAsk::kNone, system).title ==
            u"Another Crescent installation is your default browser");
    }
    CHECK(crescent::DefaultBrowserHowItAsks(DefaultBrowserSystem::kMac) == u"macOS asks you to confirm.");
    CHECK(crescent::DefaultBrowserHowItAsks(DefaultBrowserSystem::kWindows) ==
          u"Windows Settings opens so you can choose Crescent.");
    CHECK(crescent::DefaultBrowserHowItAsks(DefaultBrowserSystem::kLinux) == u"Make Default sets it right away.");
    CHECK(crescent::DefaultBrowserWhereToChoose(DefaultBrowserSystem::kLinux) ==
          u"Choose Crescent in your desktop’s default applications settings.");
    // Each system gets its own wording.
    for (auto a : kSystems)
      for (auto b : kSystems)
        if (a != b) {
          CHECK(crescent::DefaultBrowserWhereToChoose(a) != crescent::DefaultBrowserWhereToChoose(b));
        }
#if BUILDFLAG(IS_MAC)
    static_assert(crescent::kThisSystem == DefaultBrowserSystem::kMac);
#endif

    // The wait after Make Default.
    CHECK(!crescent::MakeDefaultReportsFinal(DefaultBrowserSystem::kMac));
    CHECK(crescent::MakeDefaultReportsFinal(DefaultBrowserSystem::kWindows));
    CHECK(crescent::MakeDefaultReportsFinal(DefaultBrowserSystem::kLinux));
    CHECK(crescent::KeepWaitingForDefault(base::Seconds(30), std::nullopt));
    CHECK(!crescent::KeepWaitingForDefault(crescent::kDefaultBrowserWait, std::nullopt));
    CHECK(crescent::KeepWaitingForDefault(base::Seconds(30), base::Seconds(1)));
    CHECK(!crescent::KeepWaitingForDefault(base::Seconds(30), crescent::kDefaultBrowserSettle));
    using crescent::NextDefaultBrowserAsk;
    // Becoming the default ends any request; nothing else starts one.
    for (auto ask : {DefaultBrowserAsk::kNone, DefaultBrowserAsk::kWaiting, DefaultBrowserAsk::kUnchanged}) {
      CHECK(NextDefaultBrowserAsk(ask, DefaultBrowserCheck::kDefault, false, true) == DefaultBrowserAsk::kNone);
      CHECK(NextDefaultBrowserAsk(ask, DefaultBrowserCheck::kDefault, true, false) == DefaultBrowserAsk::kNone);
    }
    CHECK(NextDefaultBrowserAsk(DefaultBrowserAsk::kNone, DefaultBrowserCheck::kNotDefault, true, false) ==
          DefaultBrowserAsk::kNone);
    CHECK(NextDefaultBrowserAsk(DefaultBrowserAsk::kUnchanged, DefaultBrowserCheck::kNotDefault, false, true) ==
          DefaultBrowserAsk::kUnchanged);
    // macOS: still asking while its dialog may be up; unchanged once the wait ends.
    CHECK(NextDefaultBrowserAsk(DefaultBrowserAsk::kWaiting, DefaultBrowserCheck::kNotDefault, false, true) ==
          DefaultBrowserAsk::kWaiting);
    CHECK(NextDefaultBrowserAsk(DefaultBrowserAsk::kWaiting, DefaultBrowserCheck::kNotDefault, false, false) ==
          DefaultBrowserAsk::kUnchanged);
    // Windows and Linux: Make Default's own answer is final.
    CHECK(NextDefaultBrowserAsk(DefaultBrowserAsk::kWaiting, DefaultBrowserCheck::kUnknown, true, true) ==
          DefaultBrowserAsk::kUnchanged);
    CHECK(NextDefaultBrowserAsk(DefaultBrowserAsk::kWaiting, DefaultBrowserCheck::kChecking, true, false) ==
          DefaultBrowserAsk::kWaiting);

    // The welcome page's line under its switch.
    const auto text_for = [&](DefaultBrowserCheck check) {
      return crescent::DescribeDefaultBrowser(check, DefaultBrowserAccess::kAllowed, DefaultBrowserAsk::kNone,
                                              DefaultBrowserSystem::kMac);
    };
    CHECK(crescent::DefaultBrowserWelcomeDetail(DefaultBrowserCheck::kDefault,
          text_for(DefaultBrowserCheck::kDefault)) == u"Crescent is your default browser.");
    CHECK(crescent::DefaultBrowserWelcomeDetail(DefaultBrowserCheck::kNotDefault,
          text_for(DefaultBrowserCheck::kNotDefault)) == u"macOS asks you to confirm.");
    CHECK(crescent::DefaultBrowserWelcomeDetail(DefaultBrowserCheck::kUnknown,
          text_for(DefaultBrowserCheck::kUnknown)) ==
          u"Crescent couldn’t check your default browser. macOS asks you to confirm.");
    // The welcome page has a switch, not a Make Default button.
    for (auto system : kSystems) {
      for (auto check : {DefaultBrowserCheck::kNotDefault, DefaultBrowserCheck::kOtherInstall,
                         DefaultBrowserCheck::kUnknown}) {
        for (auto ask : {DefaultBrowserAsk::kNone, DefaultBrowserAsk::kWaiting, DefaultBrowserAsk::kUnchanged}) {
          const auto welcome = crescent::DescribeDefaultBrowser(check, DefaultBrowserAccess::kAllowed, ask,
              system, crescent::DefaultBrowserSurface::kWelcome);
          CHECK(crescent::DefaultBrowserWelcomeDetail(check, welcome).find(u"Make Default") == std::u16string::npos);
        }
      }
    }
    CHECK(crescent::DefaultBrowserHowItAsks(DefaultBrowserSystem::kLinux, crescent::DefaultBrowserSurface::kWelcome) ==
          u"Takes effect right away.");
    CHECK(crescent::DefaultBrowserWaitingText(DefaultBrowserSystem::kMac, crescent::DefaultBrowserSurface::kWelcome) ==
          u"Choose Crescent in the macOS dialog to finish. If it isn’t showing, turn this on again.");
    CHECK(crescent::DefaultBrowserWaitingText(DefaultBrowserSystem::kMac, crescent::DefaultBrowserSurface::kSettings)
              .find(u"press Make Default again") != std::u16string::npos);
    CHECK(std::string(crescent::DefaultBrowserCheckName(DefaultBrowserCheck::kOtherInstall)) == "not-default");
    CHECK(std::string(crescent::DefaultBrowserCheckName(DefaultBrowserCheck::kDefault)) == "default");
  }
  std::cout << "DEFAULT_BROWSER_ROW_PASS\n";

  // The onboarding Spaces step: one write, in order, with icons; names the
  // Profile has (any ASCII case) or that repeat are skipped; invalid input
  // or too many changes nothing.
  {
    using crescent::AddOnboardingSpaces;
    using crescent::AddSpacesError;
    using crescent::NewSpace;
    base::DictValue empty;
    auto first = AddOnboardingSpaces(empty, {{u"Work", u"💼"}, {u"  Side project ", u"🚀"}});
    CHECK(first.error == AddSpacesError::kNone && first.ids.size() == 2u && first.skipped.empty());
    const auto* added = empty.FindList("spaces");
    CHECK(added && added->size() == 3u);  // the first Space, then the two new ones
    CHECK(*(*added)[1].GetDict().FindString("name") == "Work");
    CHECK(*(*added)[1].GetDict().FindString("icon") == "💼");
    CHECK(*(*added)[2].GetDict().FindString("name") == "Side project");
    CHECK(*(*added)[1].GetDict().FindString("id") == first.ids[0]);

    auto again = AddOnboardingSpaces(empty, {{u"work", u""}, {u"Travel", u"✈️"}, {u"TRAVEL", u""}});
    CHECK(again.error == AddSpacesError::kNone && again.ids.size() == 1u);
    CHECK(again.skipped == std::vector<std::u16string>({u"work", u"TRAVEL"}));
    CHECK(empty.FindList("spaces")->size() == 4u);
    CHECK(*(*empty.FindList("spaces"))[3].GetDict().FindString("name") == "Travel");
    CHECK(*(*empty.FindList("spaces"))[3].GetDict().FindString("icon") == "✈️");

    // A Space still being drafted in a Create Space panel doesn't take its name.
    (*empty.FindList("spaces"))[3].GetDict().Set("draft", true);
    CHECK(!crescent::OnboardingSpaceNameTaken(empty, {}, u"travel"));
    (*empty.FindList("spaces"))[3].GetDict().Remove("draft");

    const base::DictValue before = empty.Clone();
    CHECK(AddOnboardingSpaces(empty, {{u"Fine", u""}, {u"   ", u""}}).error == AddSpacesError::kInvalid);
    CHECK(AddOnboardingSpaces(empty, {{u"Fine", u"not an icon"}}).error == AddSpacesError::kInvalid);
    std::vector<NewSpace> many;
    for (int i = 0; i < 9; ++i) many.push_back({u"Space " + base::NumberToString16(i), u""});
    CHECK(AddOnboardingSpaces(empty, many).error == AddSpacesError::kTooMany);
    CHECK(empty == before);
    // A registry at its limit takes no more, and is left as it was.
    base::DictValue crowded;
    CHECK(crescent::InitializeWorkspaceRegistry(crowded));
    while (crowded.FindList("spaces")->size() < crescent::kMaxSpaces)
      CHECK(crescent::CreateSpace(crowded, u"Space " + base::NumberToString16(crowded.FindList("spaces")->size())));
    const base::DictValue crowded_before = crowded.Clone();
    CHECK(AddOnboardingSpaces(crowded, {{u"One more", u""}}).error == AddSpacesError::kFull);
    CHECK(crowded == crowded_before);
    auto none = AddOnboardingSpaces(empty, {});
    CHECK(none.error == AddSpacesError::kNone && none.ids.empty());
    for (const auto& suggestion : crescent::kSuggestedSpaces)
      CHECK(crescent::NormalizeSpaceName(suggestion.name) && crescent::IsSpaceIcon(suggestion.icon));
    for (const auto icon : crescent::kOnboardingSpaceIcons) CHECK(crescent::IsSpaceIcon(icon));
    // A look: a colour of the Profile's theme, stored on the Space's own record, with the Profile's other settings kept.
    using crescent::Theme;
    using crescent::ThemeSettings;
    ThemeSettings afterglow_profile;
    afterglow_profile.theme = Theme::kAfterglow;
    ThemeSettings lumen_profile;
    lumen_profile.theme = Theme::kLumen;
    base::DictValue looks;
    const auto with = AddOnboardingSpaces(looks, {{u"Calm", u"🌱", "sage"}, {u"Plain", u"", ""}}, afterglow_profile);
    CHECK(with.error == AddSpacesError::kNone && with.ids.size() == 2u);
    // Copied: the next write replaces the registry (and every record in it).
    const base::DictValue calm = (*looks.FindList("spaces"))[1].GetDict().Clone();
    CHECK(crescent::SpaceLookPreset(calm, Theme::kAfterglow) == "sage");
    CHECK(crescent::SpaceLookPreset(calm, Theme::kLumen).empty());  // another theme's colours aren't this theme's
    CHECK(crescent::SpaceLookPreset((*looks.FindList("spaces"))[2].GetDict(), Theme::kAfterglow).empty());  // none of its own
    const auto calm_look = crescent::SpaceLookSettings(calm, crescent::AppearanceMode::kSpectrum);
    CHECK(calm_look && calm_look->theme == crescent::ThemeRef(Theme::kAfterglow) && calm_look->preset == "sage" && calm_look->space_look);
    CHECK(AddOnboardingSpaces(looks, {{u"Blue one", u"", "blue"}}, lumen_profile).error == AddSpacesError::kNone);
    CHECK(crescent::SpaceLookPreset((*looks.FindList("spaces"))[3].GetDict(), Theme::kLumen) == "blue");
    // Only the colour changes: a dark Afterglow Profile with little grain and a custom colour of its own gives
    // the Space a preset colour, its dark scheme and its grain; another theme's Space carries no grain.
    ThemeSettings tuned = afterglow_profile;
    tuned.chosen_scheme = crescent::ThemeScheme::kDark;
    tuned.chosen_grain = 30;
    tuned.chosen_glow = 10;
    tuned.custom1 = 0xFF336699;
    tuned.custom2 = 0xFF663399;
    base::DictValue tuned_registry;
    CHECK(AddOnboardingSpaces(tuned_registry, {{u"Dusky", u"", "dusk"}}, tuned).error == AddSpacesError::kNone);
    const auto dusky = crescent::SpaceLookSettings((*tuned_registry.FindList("spaces"))[1].GetDict(), crescent::AppearanceMode::kSpectrum);
    CHECK(dusky && dusky->preset == "dusk" && dusky->scheme() == crescent::ThemeScheme::kDark && dusky->grain() == 30 &&
          dusky->glow() == 10 && !dusky->custom1 && !dusky->custom2);
    ThemeSettings lumen_grainy = lumen_profile;
    lumen_grainy.chosen_grain = 55;
    base::DictValue lumen_registry;
    CHECK(AddOnboardingSpaces(lumen_registry, {{u"Leafy", u"", "green"}}, lumen_grainy).error == AddSpacesError::kNone);
    const auto leafy = crescent::SpaceLookSettings((*lumen_registry.FindList("spaces"))[1].GetDict(), crescent::AppearanceMode::kSpectrum);
    CHECK(leafy && leafy->preset == "green" && leafy->grain() == 0);
    // A colour that isn't the theme's, or any colour under Prism (which has none), is refused and changes nothing.
    const base::DictValue kept = looks.Clone();
    CHECK(AddOnboardingSpaces(looks, {{u"X", u"", "blue"}}, afterglow_profile).error == AddSpacesError::kInvalid);
    CHECK(AddOnboardingSpaces(looks, {{u"Y", u"", "sage"}}).error == AddSpacesError::kInvalid);
    CHECK(AddOnboardingSpaces(looks, {{u"Z", u"", "not-a-colour"}}, afterglow_profile).error == AddSpacesError::kInvalid);
    CHECK(looks == kept);
    // A custom colour is not a preset.
    base::DictValue custom_colour = calm.Clone();
    custom_colour.FindDict("look")->Set("custom1", "#112233");
    CHECK(crescent::SpaceLookPreset(custom_colour, Theme::kAfterglow).empty());
    // What the step offers.
    const auto afterglow = crescent::SpaceLookChoices(Theme::kAfterglow);
    CHECK(afterglow.size() == 6u && afterglow[0].id == "sage" && afterglow[0].primary != 0 && afterglow[0].secondary != 0);
    const auto lumen_choices = crescent::SpaceLookChoices(Theme::kLumen);
    CHECK(lumen_choices.size() == 4u && lumen_choices[0].secondary == 0);
    CHECK(crescent::SpaceLookChoices(Theme::kPrism).empty());
    // The import review offers the same Afterglow colours (import_review.h keeps its own list of ids).
    CHECK(crescent::kImportLookPresets.size() == afterglow.size());
    for (const auto& choice : afterglow) CHECK(crescent::IsImportLookPreset(choice.id)) << choice.id;
  }
  std::cout << "ONBOARDING_SPACES_PASS\n";

  // Crescent export and import (crescent/crescent_export.h): the export id,
  // the theme round trip and the settings an import restores.
  {
    auto export_registry = base::MakeRefCounted<PrefRegistrySimple>();
    export_registry->RegisterStringPref(crescent::kThemePref, "prism");
    export_registry->RegisterDictionaryPref(crescent::kThemeOptionsPref);
    export_registry->RegisterStringPref(crescent::kAppearanceModePref, crescent::kAppearanceSpectrum);
    export_registry->RegisterStringPref(crescent::kExportIdPref, std::string());
    export_registry->RegisterIntegerPref(crescent::kAutoArchiveHours, 12);
    export_registry->RegisterIntegerPref(crescent::kNewDocumentProvider, 0);
    export_registry->RegisterBooleanPref(crescent::kSoundEffects, true);
    export_registry->RegisterBooleanPref(crescent::kTabSwitcherPref, true);
    export_registry->RegisterListPref(crescent::kLinkRoutesPref);
    auto export_user = base::MakeRefCounted<InMemoryPrefStore>();
    auto export_managed = base::MakeRefCounted<InMemoryPrefStore>();
    PrefServiceFactory export_factory;
    export_factory.set_user_prefs(export_user);
    export_factory.set_managed_prefs(export_managed);
    auto source = export_factory.Create(export_registry.get());
    // The id is made once and kept.
    const std::string id = crescent::EnsureExportId(source.get());
    CHECK(base::Uuid::ParseLowercase(id).is_valid());
    CHECK_EQ(crescent::EnsureExportId(source.get()), id);
    // A theme with its options survives the round trip into another Profile.
    crescent::ThemeSettings lumen;
    lumen.theme = crescent::Theme::kLumen;
    lumen.chosen_scheme = crescent::ThemeScheme::kDark;
    lumen.chosen_texture = crescent::SidebarTexture::kDots;
    CHECK(crescent::WriteThemeSettings(source.get(), lumen));
    crescent::ThemeSettings afterglow;
    afterglow.theme = crescent::Theme::kAfterglow;
    afterglow.custom1 = crescent::PrismRGB(0x33, 0x66, 0xff);
    afterglow.chosen_grain = 30;
    CHECK(crescent::WriteThemeSettings(source.get(), afterglow));
    CHECK(crescent::WriteThemeSettings(source.get(), lumen));  // Lumen current, Afterglow kept.
    CHECK(crescent::WriteAppearanceMode(source.get(), crescent::AppearanceMode::kMono));
    const base::DictValue appearance = crescent::ExportAppearance(source.get());
    CHECK(*appearance.FindString("theme") == "lumen" && *appearance.FindString("mode") == "mono");
    auto target_user = base::MakeRefCounted<InMemoryPrefStore>();
    PrefServiceFactory target_factory;
    target_factory.set_user_prefs(target_user);
    target_factory.set_managed_prefs(base::MakeRefCounted<InMemoryPrefStore>());
    auto target = target_factory.Create(export_registry.get());
    CHECK(crescent::ImportAppearance(target.get(), appearance));
    CHECK(crescent::ReadTheme(target.get()) == crescent::ThemeRef(crescent::Theme::kLumen));
    CHECK(crescent::ReadThemeSettings(target.get()) == crescent::ReadThemeSettings(source.get()));
    CHECK(crescent::ReadThemeSettings(target.get(), crescent::Theme::kAfterglow).custom1 == afterglow.custom1);
    CHECK(crescent::ReadThemeSettings(target.get(), crescent::Theme::kAfterglow).grain() == 30);
    CHECK(crescent::ReadAppearanceMode(target.get()) == crescent::AppearanceMode::kMono);
    // An export says which defaults its looks are of. An older one takes the steps it missed, as a Profile's own looks do: before 1 its 55 and 60 become 20
    // and 35, and before 2 what is the theme's own goes. A version 2 export keeps every value.
    CHECK_EQ(appearance.FindInt("defaults_version").value_or(0), 2);
    {
      crescent::ThemeSettings loud = afterglow;
      loud.chosen_grain = 55;
      loud.chosen_glow = 60;
      loud.chosen_scheme = crescent::ThemeScheme::kAuto;  // Afterglow's own, as an older build wrote it out
      auto loud_user = base::MakeRefCounted<InMemoryPrefStore>();
      PrefServiceFactory loud_factory;
      loud_factory.set_user_prefs(loud_user);
      auto exporter = loud_factory.Create(export_registry.get());
      CHECK(crescent::WriteThemeSettings(exporter.get(), loud));
      base::DictValue loud_file = crescent::ExportAppearance(exporter.get());
      // A theme that is not on this computer keeps its numbers either way.
      base::DictValue gone;
      gone.Set("rules", "afterglow");
      gone.Set("grain", 55);
      gone.Set("glow", 60);
      loud_file.FindDict("options")->Set("gone", std::move(gone));
      for (const std::optional<int> version : {std::optional<int>(), std::optional<int>(0), std::optional<int>(1), std::optional<int>(2)}) {
        base::DictValue file = loud_file.Clone();
        if (version) {
          file.Set("defaults_version", *version);
        } else {
          file.Remove("defaults_version");
        }
        const bool old = version.value_or(0) < 1;
        const bool full = version.value_or(0) >= 2;
        auto user_store = base::MakeRefCounted<InMemoryPrefStore>();
        PrefServiceFactory into_factory;
        into_factory.set_user_prefs(user_store);
        auto into = into_factory.Create(export_registry.get());
        CHECK(crescent::ImportAppearance(into.get(), file));
        const auto read = crescent::ReadThemeSettings(into.get(), crescent::Theme::kAfterglow);
        CHECK(read.grain() == (old ? 20 : 55) && read.glow() == (old ? 35 : 60)) << version.value_or(-1) << " " << read.grain() << " " << read.glow();
        CHECK(read.chosen_grain.has_value() == !old && read.chosen_glow.has_value() == !old && read.chosen_scheme.has_value() == full)
            << version.value_or(-1);
        const auto* kept = into->GetDict(crescent::kThemeOptionsPref).FindDict("gone");
        CHECK(kept && kept->FindInt("grain") == 55 && kept->FindInt("glow") == 60);
      }
    }
    // An unknown theme changes nothing.
    base::DictValue unknown;
    unknown.Set("theme", "plaid");
    CHECK(!crescent::ImportAppearance(target.get(), unknown));
    CHECK(crescent::ReadTheme(target.get()) == crescent::ThemeRef(crescent::Theme::kLumen));
    // Settings: known ones with the right type and value; link routes (which
    // name Space ids) and anything unknown or wrong stay out.
    base::DictValue settings;
    settings.Set(crescent::kAutoArchiveHours, 24);
    settings.Set(crescent::kSoundEffects, false);
    settings.Set(crescent::kTabSwitcherPref, "yes");          // wrong type
    settings.Set(crescent::kNewDocumentProvider, 9);          // out of range
    settings.Set(crescent::kLinkRoutesPref, base::ListValue());
    settings.Set("crescent.unknown", true);
    CHECK_EQ(crescent::ImportOrganizationSettings(target.get(), settings), 2u);
    CHECK_EQ(target->GetInteger(crescent::kAutoArchiveHours), 24);
    CHECK(!target->GetBoolean(crescent::kSoundEffects));
    CHECK(target->GetBoolean(crescent::kTabSwitcherPref));
    CHECK_EQ(target->GetInteger(crescent::kNewDocumentProvider), 0);
    settings.Set(crescent::kAutoArchiveHours, 5);  // not an interval Settings offers
    CHECK_EQ(crescent::ImportOrganizationSettings(target.get(), settings), 1u);
    CHECK_EQ(target->GetInteger(crescent::kAutoArchiveHours), 24);
    // A managed setting isn't overwritten.
    export_managed->SetValue(crescent::kSoundEffects, base::Value(true), 0);
    settings.Set(crescent::kSoundEffects, false);
    CHECK_EQ(crescent::ImportOrganizationSettings(source.get(), settings), 0u);
    CHECK(source->GetBoolean(crescent::kSoundEffects));
    std::cout << "CRESCENT_EXPORT_PASS\n";
  }

  // The Archive in an export (crescent/archive_export.h).
  {
    using crescent::ArchiveRecord;
    const std::string a = "11111111-1111-4111-8111-111111111111", b = "22222222-2222-4222-8222-222222222222",
                      c = "33333333-3333-4333-8333-333333333333";
    base::DictValue good;
    good.Set("id", a);
    good.Set("url", "https://a.example/?q=1");
    good.Set("title", "A");
    good.Set("space", "s1");
    good.Set("reason", "auto");
    good.Set("closedMs", 1700000000000.0);
    const auto record = crescent::ArchiveRecordFromDict(good);
    const ArchiveRecord parsed_good_for_cap = *record;
    CHECK(record && record->id == a && record->closed_ms == 1700000000000 && record->reason == "auto");
    CHECK(crescent::ArchiveRecordFromDict(crescent::ArchiveRecordToDict(*record)) == record);
    // Refused: no id or a bad one, an address that isn't a page, no Space, an unknown reason, an over-long address.
    for (int what = 0; what < 6; ++what) {
      base::DictValue bad = good.Clone();
      if (what == 0) bad.Set("id", "A");
      if (what == 1) bad.Set("url", "javascript:alert(1)");
      if (what == 2) bad.Set("space", "");
      if (what == 3) bad.Set("reason", "sometimes");
      if (what == 4) bad.Set("url", "https://a.example/" + std::string(crescent::kMaxArchiveURLBytes, 'x'));
      if (what == 5) bad.Remove("url");
      CHECK(!crescent::ArchiveRecordFromDict(bad)) << what;
    }
    // A file address is a page; a missing or absurd time is no time, not a refusal.
    base::DictValue file = good.Clone();
    file.Set("url", "file:///tmp/a.html");
    file.Set("closedMs", -5.0);
    CHECK(crescent::ArchiveRecordFromDict(file) && crescent::ArchiveRecordFromDict(file)->closed_ms == 0);
    file.Set("closedMs", 9e15);
    CHECK(crescent::ArchiveRecordFromDict(file)->closed_ms == 0);
    file.Remove("closedMs");
    CHECK(crescent::ArchiveRecordFromDict(file)->closed_ms == 0);

    // A sign-in in an address goes; a long title is cut, not a reason to lose the page; an over-long address is refused.
    base::DictValue login = good.Clone();
    login.Set("url", "https://user:secret@a.example/x");
    const auto cleaned = crescent::ArchiveRecordFromDict(login);
    CHECK(cleaned && cleaned->url == "https://a.example/x");
    // The Archive shows an address without it too (a row's subtitle and its tooltip), whatever the record says (the one rule is in url_display.h; pin_state_smoke tests it).
    CHECK(crescent::WithoutUserInfo(GURL("https://user:secret@a.example/x?y=1#z")).spec() == "https://a.example/x?y=1#z");
    CHECK(crescent::WithoutUserInfo(GURL("https://user@a.example/x")).spec() == "https://a.example/x");
    CHECK(crescent::WithoutUserInfo(GURL("https://:secret@a.example/x")).spec() == "https://a.example/x");
    CHECK(crescent::WithoutUserInfo(GURL("https://a.example/@x:y")).spec() == "https://a.example/@x:y");
    CHECK(crescent::WithoutUserInfo(GURL("file:///tmp/a.html")).spec() == "file:///tmp/a.html");
    // One limit for a page's address everywhere: what the importer takes is what the Archive holds.
    CHECK_EQ(crescent::kMaxArchiveURLBytes, crescent::kMaxPageURLBytes);
    CHECK_EQ(crescent::kMaxPageURLBytes, 8192u);
    CHECK(crescent::IsBlankImportedPage("about:blank") && crescent::IsBlankImportedPage("") &&
          !crescent::IsBlankImportedPage("https://a.example/"));
    base::DictValue long_title = good.Clone();
    std::string accented;
    for (int i = 0; i < 5000; ++i) accented += "é";  // 10,000 bytes
    long_title.Set("title", accented);
    const auto cut = crescent::ArchiveRecordFromDict(long_title);
    CHECK(cut && cut->title.size() <= crescent::kMaxArchiveTitleBytes && cut->title.size() >= crescent::kMaxArchiveTitleBytes - 1);
    base::DictValue long_url = good.Clone();
    long_url.Set("url", "https://a.example/" + std::string(crescent::kMaxArchiveURLBytes, 'x'));
    CHECK(!crescent::ArchiveRecordFromDict(long_url));

    // The whole list is capped by bytes too: records with the largest addresses stop at the cap, oldest dropped on merge.
    base::ListValue fat;
    for (size_t i = 0; i < 400; ++i) {
      base::DictValue big = good.Clone();
      big.Set("id", base::Uuid::GenerateRandomV4().AsLowercaseString());
      big.Set("url", "https://a.example/" + std::string(crescent::kMaxArchiveURLBytes - 40, 'y'));
      big.Set("closedMs", 1700000000000.0 + static_cast<double>(i));
      fat.Append(std::move(big));
    }
    const auto fat_records = crescent::ParseArchiveList(&fat);
    CHECK(fat_records.size() < 400 && fat_records.size() * (crescent::kMaxArchiveURLBytes - 40) <= crescent::kMaxArchiveListBytes);
    const auto fat_merged = crescent::MergeArchive(fat_records, {parsed_good_for_cap});
    CHECK(fat_merged.size() <= fat_records.size() + 1);

    // Each id once (the first), bad records dropped, newest first when merged.
    base::ListValue list;
    list.Append(good.Clone());
    base::DictValue again = good.Clone();
    again.Set("title", "A again");
    list.Append(std::move(again));
    list.Append(base::Value("not a record"));
    base::DictValue newer_page = good.Clone();
    newer_page.Set("id", b);
    newer_page.Set("closedMs", 1700000500000.0);
    list.Append(std::move(newer_page));
    base::DictValue untimed_page = good.Clone();
    untimed_page.Set("id", c);
    untimed_page.Remove("closedMs");
    list.Append(std::move(untimed_page));
    const auto parsed = crescent::ParseArchiveList(&list);
    CHECK_EQ(parsed.size(), 3u);
    CHECK(parsed[0].title == "A");
    const auto merged = crescent::MergeArchive({parsed[0]}, parsed);
    CHECK_EQ(merged.size(), 3u);
    CHECK(merged[0].id == b && merged[1].id == a && merged[2].id == c);  // newest first, no time last
    // The record already there is kept as it is.
    ArchiveRecord edited = parsed[0];
    edited.title = "Mine";
    CHECK(crescent::MergeArchive({edited}, parsed)[1].title == "Mine");
    CHECK(crescent::ParseArchiveList(nullptr).empty());
    // The cap.
    base::ListValue many;
    for (size_t i = 0; i < crescent::kMaxArchiveRecords + 50; ++i) {
      base::DictValue extra = good.Clone();
      extra.Set("id", base::Uuid::GenerateRandomV4().AsLowercaseString());
      many.Append(std::move(extra));
    }
    CHECK_EQ(crescent::ParseArchiveList(&many).size(), crescent::kMaxArchiveRecords);
    auto removable = parsed;
    CHECK(crescent::RemoveArchiveRecord(removable, b) && removable.size() == 2 && !crescent::RemoveArchiveRecord(removable, b));

    // An import adds the records to the Profile's own list, each page once.
    auto archive_registry = base::MakeRefCounted<PrefRegistrySimple>();
    archive_registry->RegisterListPref(crescent::kImportedArchivePref);
    auto archive_user = base::MakeRefCounted<InMemoryPrefStore>();
    auto archive_managed = base::MakeRefCounted<InMemoryPrefStore>();
    PrefServiceFactory archive_factory;
    archive_factory.set_user_prefs(archive_user);
    archive_factory.set_managed_prefs(archive_managed);
    auto target = archive_factory.Create(archive_registry.get());
    base::DictValue profile;
    profile.Set("archive", crescent::ArchiveListToValue({parsed[0], parsed[1]}));
    crescent::ApplyImportedProfile(target.get(), profile);
    CHECK_EQ(crescent::ParseArchiveList(&target->GetList(crescent::kImportedArchivePref)).size(), 2u);
    // Importing the same export again adds nothing; a newer one adds only what's new.
    CHECK_EQ(crescent::ImportArchive(target.get(), crescent::ArchiveListToValue({parsed[0], parsed[1]})), 0u);
    CHECK_EQ(crescent::ImportArchive(target.get(), crescent::ArchiveListToValue(parsed)), 1u);
    CHECK_EQ(crescent::ParseArchiveList(&target->GetList(crescent::kImportedArchivePref)).size(), 3u);
    // At the cap, newer records replace the oldest and the import still writes (and counts what is new).
    {
      base::ListValue full;
      for (size_t i = 0; i < crescent::kMaxArchiveRecords; ++i) {
        base::DictValue old_page = good.Clone();
        old_page.Set("id", base::Uuid::GenerateRandomV4().AsLowercaseString());
        old_page.Set("closedMs", 1000.0 + static_cast<double>(i));
        full.Append(std::move(old_page));
      }
      target->SetList(crescent::kImportedArchivePref, std::move(full));
      base::DictValue newest = good.Clone();
      newest.Set("id", c);
      newest.Set("closedMs", 1800000000000.0);
      base::ListValue incoming;
      incoming.Append(std::move(newest));
      CHECK_EQ(crescent::ImportArchive(target.get(), incoming), 1u);
      const auto after = crescent::ParseArchiveList(&target->GetList(crescent::kImportedArchivePref));
      CHECK_EQ(after.size(), crescent::kMaxArchiveRecords);
      CHECK(after.front().id == c);
    }
    // A managed list isn't written; a Profile without the list isn't either.
    archive_managed->SetValue(crescent::kImportedArchivePref, base::Value(base::ListValue()), 0);
    CHECK_EQ(crescent::ImportArchive(target.get(), crescent::ArchiveListToValue({merged[0]})), 0u);
    CHECK_EQ(crescent::ImportArchive(nullptr, base::ListValue()), 0u);
    std::cout << "ARCHIVE_EXPORT_PASS\n";
  }

  // The new tab page is never a setting (owner decision 2026-12-06): an export from an older build that carries
  // the old Start Page choices restores nothing for them, and a new export never writes them.
  {
    auto start_registry = base::MakeRefCounted<PrefRegistrySimple>();
    PrefServiceFactory start_factory;
    start_factory.set_user_prefs(base::MakeRefCounted<InMemoryPrefStore>());
    auto start_prefs = start_factory.Create(start_registry.get());
    base::DictValue start_settings;
    start_settings.Set("crescent.new_tab_page", 0);
    start_settings.Set("crescent.start_page_content", 1);
    CHECK_EQ(crescent::ImportOrganizationSettings(start_prefs.get(), start_settings), 0u);
    const base::DictValue start_exported = crescent::ExportOrganizationSettings(start_prefs.get());
    CHECK(!start_exported.Find("crescent.new_tab_page") && !start_exported.Find("crescent.start_page_content"));
    for (const char* key : crescent::kPortableSettingKeys)
      CHECK(std::string_view(key) != "crescent.new_tab_page" && std::string_view(key) != "crescent.start_page_content");
    std::cout << "NEW_TAB_SETTINGS_PASS\n";
  }

  // Peek's size and dimming are portable settings within their range (crescent/peek_policy.h).
  {
    auto peek_registry = base::MakeRefCounted<PrefRegistrySimple>();
    peek_registry->RegisterIntegerPref(crescent::kPeekSizePref, crescent::kDefaultPeekSize);
    peek_registry->RegisterIntegerPref(crescent::kPeekDimPref, crescent::kDefaultPeekDim);
    PrefServiceFactory peek_factory;
    peek_factory.set_user_prefs(base::MakeRefCounted<InMemoryPrefStore>());
    peek_factory.set_managed_prefs(base::MakeRefCounted<InMemoryPrefStore>());
    auto peek_prefs = peek_factory.Create(peek_registry.get());
    base::DictValue peek_settings;
    peek_settings.Set(crescent::kPeekSizePref, 3);  // out of range
    peek_settings.Set(crescent::kPeekDimPref, 3);
    CHECK_EQ(crescent::ImportOrganizationSettings(peek_prefs.get(), peek_settings), 1u);
    CHECK_EQ(peek_prefs->GetInteger(crescent::kPeekSizePref), crescent::kDefaultPeekSize);
    CHECK_EQ(peek_prefs->GetInteger(crescent::kPeekDimPref), 3);
    peek_settings.Set(crescent::kPeekSizePref, 0);
    peek_settings.Set(crescent::kPeekDimPref, 4);  // out of range
    CHECK_EQ(crescent::ImportOrganizationSettings(peek_prefs.get(), peek_settings), 1u);
    CHECK_EQ(peek_prefs->GetInteger(crescent::kPeekSizePref), 0);
    CHECK_EQ(peek_prefs->GetInteger(crescent::kPeekDimPref), 3);
    std::cout << "PEEK_SETTINGS_PASS\n";
  }

  // The Appearance choices (page frame, tab size and spacing, sidebar side, Favorites per row, dimming) are
  // portable settings within their choices: an export of a right-hand, compact sidebar restores as one.
  {
    auto look_registry = base::MakeRefCounted<PrefRegistrySimple>();
    look_registry->RegisterIntegerPref(crescent::kPageFramePref, 0);
    look_registry->RegisterIntegerPref(crescent::kFavoriteColumnsPref, crescent::kDefaultFavoriteColumns);
    look_registry->RegisterBooleanPref(crescent::kDimUnloadedPref, false);
    look_registry->RegisterIntegerPref(crescent::kTabScalePref, crescent::kDefaultTabScale);
    look_registry->RegisterIntegerPref(crescent::kTabSpacingPref, crescent::kDefaultTabSpacing);
    look_registry->RegisterIntegerPref(crescent::kSidebarSidePref, crescent::kDefaultSidebarSide);
    PrefServiceFactory look_factory;
    look_factory.set_user_prefs(base::MakeRefCounted<InMemoryPrefStore>());
    look_factory.set_managed_prefs(base::MakeRefCounted<InMemoryPrefStore>());
    auto source_look = look_factory.Create(look_registry.get());
    source_look->SetInteger(crescent::kSidebarSidePref, 1);
    source_look->SetInteger(crescent::kTabScalePref, 0);
    source_look->SetInteger(crescent::kTabSpacingPref, 2);
    source_look->SetInteger(crescent::kFavoriteColumnsPref, 3);
    source_look->SetInteger(crescent::kPageFramePref, 2);
    source_look->SetBoolean(crescent::kDimUnloadedPref, true);
    const base::DictValue carried = crescent::ExportOrganizationSettings(source_look.get());
    PrefServiceFactory target_factory;
    target_factory.set_user_prefs(base::MakeRefCounted<InMemoryPrefStore>());
    target_factory.set_managed_prefs(base::MakeRefCounted<InMemoryPrefStore>());
    auto target_look = target_factory.Create(look_registry.get());
    CHECK_EQ(crescent::ImportOrganizationSettings(target_look.get(), carried), 6u);
    CHECK_EQ(target_look->GetInteger(crescent::kSidebarSidePref), 1);
    CHECK_EQ(target_look->GetInteger(crescent::kTabScalePref), 0);
    CHECK_EQ(target_look->GetInteger(crescent::kTabSpacingPref), 2);
    CHECK_EQ(target_look->GetInteger(crescent::kFavoriteColumnsPref), 3);
    CHECK_EQ(target_look->GetInteger(crescent::kPageFramePref), 2);
    CHECK(target_look->GetBoolean(crescent::kDimUnloadedPref));
    // A value that is not one of the choices is not restored.
    base::DictValue bad_look;
    bad_look.Set(crescent::kSidebarSidePref, 2);
    bad_look.Set(crescent::kTabScalePref, -1);
    bad_look.Set(crescent::kTabSpacingPref, 3);
    bad_look.Set(crescent::kFavoriteColumnsPref, 7);
    bad_look.Set(crescent::kPageFramePref, 9);
    CHECK_EQ(crescent::ImportOrganizationSettings(target_look.get(), bad_look), 0u);
    CHECK_EQ(target_look->GetInteger(crescent::kSidebarSidePref), 1);
    CHECK_EQ(target_look->GetInteger(crescent::kFavoriteColumnsPref), 3);
    // Five or six, which an older build could choose, is not restored either: more than four to a row is gone.
    base::DictValue old_look;
    old_look.Set(crescent::kFavoriteColumnsPref, 6);
    CHECK_EQ(crescent::ImportOrganizationSettings(target_look.get(), old_look), 0u);
    CHECK_EQ(target_look->GetInteger(crescent::kFavoriteColumnsPref), 3);
    std::cout << "APPEARANCE_EXPORT_PASS\n";
  }

  // Search options are portable settings: SafeSearch (a boolean) and the private window's engine keyword (short, plain).
  {
    auto search_registry = base::MakeRefCounted<PrefRegistrySimple>();
    search_registry->RegisterBooleanPref(crescent::kSafeSearchPref, false);
    search_registry->RegisterStringPref(crescent::kPrivateEnginePref, std::string());
    PrefServiceFactory search_factory;
    search_factory.set_user_prefs(base::MakeRefCounted<InMemoryPrefStore>());
    search_factory.set_managed_prefs(base::MakeRefCounted<InMemoryPrefStore>());
    auto search_prefs = search_factory.Create(search_registry.get());
    base::DictValue search_settings;
    search_settings.Set(crescent::kSafeSearchPref, true);
    search_settings.Set(crescent::kPrivateEnginePref, "duckduckgo.com");
    CHECK_EQ(crescent::ImportOrganizationSettings(search_prefs.get(), search_settings), 2u);
    CHECK(search_prefs->GetBoolean(crescent::kSafeSearchPref) && search_prefs->GetString(crescent::kPrivateEnginePref) == "duckduckgo.com");
    // A keyword with a space or a control character, or an enormous one, is not an engine's; the wrong type isn't either.
    for (const std::string& bad : {std::string("two words"), std::string("tab\there"), std::string(65, 'a'), std::string("a\x7f")}) {
      search_settings.Set(crescent::kPrivateEnginePref, bad);
      search_settings.Set(crescent::kSafeSearchPref, "yes");
      CHECK_EQ(crescent::ImportOrganizationSettings(search_prefs.get(), search_settings), 0u);
    }
    CHECK(search_prefs->GetString(crescent::kPrivateEnginePref) == "duckduckgo.com");
    std::cout << "SEARCH_SETTINGS_PASS\n";
  }

  // Quick Window's idle close and hotkey are portable settings within their choices.
  {
    auto quick_registry = base::MakeRefCounted<PrefRegistrySimple>();
    quick_registry->RegisterIntegerPref(crescent::kQuickWindowIdlePref, 0);
    quick_registry->RegisterIntegerPref(crescent::kQuickWindowHotkeyPref, 0);
    PrefServiceFactory quick_factory;
    quick_factory.set_user_prefs(base::MakeRefCounted<InMemoryPrefStore>());
    quick_factory.set_managed_prefs(base::MakeRefCounted<InMemoryPrefStore>());
    auto quick_prefs = quick_factory.Create(quick_registry.get());
    base::DictValue quick_settings;
    quick_settings.Set(crescent::kQuickWindowIdlePref, 60);
    quick_settings.Set(crescent::kQuickWindowHotkeyPref, 2);
    CHECK_EQ(crescent::ImportOrganizationSettings(quick_prefs.get(), quick_settings), 2u);
    quick_settings.Set(crescent::kQuickWindowIdlePref, 15);   // not one of the choices
    quick_settings.Set(crescent::kQuickWindowHotkeyPref, 3);  // out of range
    CHECK_EQ(crescent::ImportOrganizationSettings(quick_prefs.get(), quick_settings), 0u);
    CHECK_EQ(quick_prefs->GetInteger(crescent::kQuickWindowIdlePref), 60);
    CHECK_EQ(quick_prefs->GetInteger(crescent::kQuickWindowHotkeyPref), 2);
    std::cout << "QUICK_WINDOW_SETTINGS_PASS\n";
  }

  // Export Bookmarks (ExportBookmarksHtml): Favorites, then each Space with
  // its folders among its pins, as the sidebar shows them; pins once.
  {
    const auto data = base::JSONReader::Read(R"({
      "organization":{
        "crescent.workspace_registry":{"version":1,"spaces":[
          {"id":"s1","name":"Work <& Play>"},{"id":"s2","name":"Empty"},{"id":"s3","name":"Draft","draft":true}]},
        "crescent.sidebar_folders":{"version":1,"folders":[
          {"id":"f1","name":"Reading","space_id":"s1","parent_id":"","before_pin":"p2","slot":1},
          {"id":"f2","name":"Inner","space_id":"s1","parent_id":"f1"},
          {"id":"loop","name":"Loop","space_id":"s1","parent_id":"loop"}]}},
      "windows":[
        {"tabs":[
          {"id":"a","url":"https://a.example/","title":"A","pinned":true,"favorite":true,"space":"s1"},
          {"id":"p1","url":"https://p1.example/?a=1&b=2","title":"P1 \"quoted\"","pinned":true,"space":"s1","folder":""},
          {"id":"p2","url":"https://p2.example/","title":"P2","pinned":true,"space":"s1","folder":"","pinName":"Renamed"},
          {"id":"r1","url":"https://r1.example/","title":"R1","pinned":true,"space":"s1","folder":"f1"},
          {"id":"b","url":"https://b.example/","title":"<b>B</b>","pinned":true,"space":"s1","folder":"f2"},
          {"id":"t","url":"https://today.example/","title":"Today","pinned":false,"space":"s1"},
          {"id":"nl","url":"https://nl.example/","title":"Two\nlines","pinned":true,"space":"gone","folder":""}]},
        {"tabs":[{"id":"p1","url":"https://p1.example/?a=1&b=2","title":"P1 \"quoted\"","pinned":true,"space":"s1","folder":""}]}]})",
                                             base::JSON_PARSE_RFC);
    CHECK(data && data->is_dict());
    const std::string html = crescent::ExportBookmarksHtml(data->GetDict());
    auto at = [&](std::string_view needle) { return html.find(needle); };
    CHECK(html.starts_with("<!DOCTYPE NETSCAPE-Bookmark-file-1>"));
    CHECK(at("<H3>Favorites</H3>") < at("https://a.example/"));
    CHECK(at("https://a.example/") < at("<H3>Work &lt;&amp; Play&gt;</H3>"));
    // P1, then the Reading folder (before P2), then P2 under its name.
    CHECK(at("P1 &quot;quoted&quot;") < at("<H3>Reading</H3>") && at("<H3>Reading</H3>") < at(">Renamed</A>"));
    CHECK(at("https://p1.example/?a=1&amp;b=2") != std::string::npos);
    // Inside Reading: its pin, then Inner (no placement: after the pins).
    CHECK(at("https://r1.example/") < at("<H3>Inner</H3>") && at("<H3>Inner</H3>") < at("&lt;b&gt;B&lt;/b&gt;"));
    CHECK(at("<H3>Loop</H3>") != std::string::npos);    // a folder in a cycle still comes
    CHECK(at("<H3>Empty</H3>") != std::string::npos && at("Draft") == std::string::npos);
    CHECK(at("today.example") == std::string::npos);    // open tabs aren't bookmarks
    CHECK(html.find("https://p1.example/") == html.rfind("https://p1.example/"));  // once
    CHECK(html.ends_with("</DL><p>\n"));
    // One line per entry; a pin of an unknown Space sits in the first.
    CHECK(at(">Two lines</A>") != std::string::npos && at(">Two lines</A>") < at("<H3>Empty</H3>"));
    std::cout << "CRESCENT_BOOKMARKS_PASS\n";
  }
  ProfileThemeSection();
  ProfileThemeEdits(task_environment);
  ThemeValuesStored();
  MenuNamesInShortcuts();
  KeybindingsFileTab();
}
