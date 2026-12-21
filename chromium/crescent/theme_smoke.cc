// Copyright 2026 Crescent Authors. MIT License.
// Theme invariants: every theme, preset and light/dark state keeps readable
// contrast; settings round-trip through prefs and refuse managed prefs; seeds
// are unique per colour identity; imports preselect the right theme.
#include <array>
#include <iostream>
#include <set>

#include "crescent/theme_test_support.h"
#include "crescent/look_history.h"
#include "crescent/page_frame.h"
#include "crescent/tab_appearance.h"
#include "crescent/snooze_icon.h"
#include "crescent/split_row.h"
#include "ui/color/color_provider.h"
#include "ui/color/color_provider_key.h"
#include "crescent/theme_slots.h"
#include "base/at_exit.h"
#include "base/check.h"
#include "base/check_op.h"
#include "components/prefs/in_memory_pref_store.h"
#include "components/prefs/pref_registry_simple.h"
#include "components/prefs/pref_service_factory.h"
#include "crescent/theme_mixer.h"
#include "crescent/themes.h"

namespace {
using crescent::Theme;
using crescent::ThemeSettings;
using crescent::themecolor::Contrast;

int checks = 0;
int failures = 0;
void Require(bool ok, const std::string& what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::cerr << "FAIL " << what << "\n";
  }
}

std::string Label(const ThemeSettings& s, bool dark) {
  std::string out = s.theme.id;
  out += "/" + (s.preset.empty() ? std::string("default") : s.preset);
  if (s.custom1) out += "/" + crescent::themecolor::ToHex(*s.custom1);
  out += dark ? "/dark" : "/light";
  return out;
}

struct MinimumContrast {
  double ratio = 22;
  std::string label;
  double due_ratio = 22;
  double hovered_ratio = 22;
  std::string hovered_label;
};
using IndicatorMinima = std::array<std::array<MinimumContrast, 2>, 2>;  // Light/dark, standard/increased contrast.

void CheckTokens(const ThemeSettings& s, bool system_dark, IndicatorMinima& indicator_minimum) {
  const auto t = crescent::ResolveTheme(s, system_dark);
  const std::string l = Label(s, t.dark);
  const auto mid = crescent::themecolor::Mix(t.sidebar_top, t.sidebar_bottom, 0.5);
  for (bool increased : {false, true}) {
    ui::ColorProviderKey key;
    key.user_color = crescent::RegisterThemeSeed(s);
    key.color_mode = t.dark ? ui::ColorProviderKey::ColorMode::kDark : ui::ColorProviderKey::ColorMode::kLight;
    if (increased) key.contrast_mode = ui::ColorProviderKey::ContrastMode::kHigh;
    ui::ColorProvider provider;
    crescent::AddCrescentColorMixer(&provider, key);
    const auto ink = provider.GetColor(crescent::kSidebarSnoozeForeground);
    const auto sidebar = crescent::AdjustThemeForAccessibility(t, false, increased);
    const double ratio = std::min(Contrast(ink, sidebar.sidebar_top), Contrast(ink, sidebar.sidebar_bottom));
    const auto overlay = crescent::themecolor::WithAlpha(sidebar.tab_text, crescent::SplitRowHoverAlpha(increased));
    const double hovered = std::min(Contrast(ink, crescent::OpaqueOver(sidebar.sidebar_top, overlay)),
                                    Contrast(ink, crescent::OpaqueOver(sidebar.sidebar_bottom, overlay)));
    Require(hovered >= 3.0, l + " hovered sidebar wake icon contrast");
    const auto due_background = provider.GetColor(crescent::kSidebarDueBackground);
    const double due = Contrast(ink, due_background);
    Require(crescent::themecolor::A(due_background) == 255 && due >= 4.5, l + " opaque Due badge contrast");
    Require(ink == sidebar.tab_text, l + " snooze indicator uses sidebar row ink");
    Require(ratio >= 4.5, l + " snooze countdown contrast");
    Require(ratio >= 3.0, l + " snooze clock and wake icon contrast");
    auto& minimum = indicator_minimum[t.dark][increased];
    if (!s.custom1 && ratio < minimum.ratio) {
      minimum.ratio = ratio;
      minimum.label = l;
    }
    if (!s.custom1) minimum.due_ratio = std::min(minimum.due_ratio, due);
    if (!s.custom1 && hovered < minimum.hovered_ratio) {
      minimum.hovered_ratio = hovered;
      minimum.hovered_label = l;
    }
  }
  // Sidebar text over both ends of the gradient (Prism's facets sit over void).
  Require(Contrast(t.tab_text, t.sidebar_top) >= 4.5, l + " tab text on sidebar top");
  Require(Contrast(t.tab_text, t.sidebar_bottom) >= 4.5, l + " tab text on sidebar bottom");
  Require(Contrast(t.tab_selected_text, t.tab_selected) >= 4.5, l + " selected tab text");
  Require(Contrast(t.text, t.toolbar) >= 4.5, l + " toolbar text");
  Require(Contrast(t.text, t.omnibox) >= 4.5, l + " omnibox text");
  Require(Contrast(t.text_dim, mid) >= 3.0, l + " dim text on sidebar");
  Require(Contrast(t.icon, t.toolbar) >= 3.0, l + " icons on toolbar");
  Require(Contrast(t.panel_text, t.panel) >= 7.0, l + " command bar text");
  Require(Contrast(t.panel_dim, t.panel) >= 3.0, l + " command bar secondary text");
  Require(Contrast(t.panel_selected_text, t.panel_selected) >= 4.5, l + " command bar selected row");
  // The page bars: address, quieter text, warnings and the hover plate.
  Require(Contrast(t.page_bar_text, t.page_bar) >= 7.0, l + " page bar address");
  Require(Contrast(t.page_bar_dim, t.page_bar) >= 4.5, l + " page bar quiet text");
  Require(Contrast(t.page_bar_danger, t.page_bar) >= 4.5, l + " page bar danger warning");
  Require(Contrast(t.page_bar_text, t.page_bar_hover) >= 4.5, l + " page bar hovered button");
  Require(Contrast(t.page_bar, t.frame) >= 1.03, l + " page bar stands out from the frame");
  Require(crescent::themecolor::A(t.page_bar) == 0xFF && t.page_bar_line == 0, l + " opaque page bar, no line");
  // The selected tab must be distinguishable from the sidebar around it.
  Require(Contrast(t.tab_selected, mid) >= 1.08 || t.theme == Theme::kLumen, l + " selected tab stands out");
  Require(t.dark == (crescent::themecolor::Luminance(t.frame) < 0.2), l + " frame matches light/dark");
  Require(crescent::themecolor::A(t.frame) == 0xFF && crescent::themecolor::A(t.panel) == 0xFF,
          l + " opaque frame and panel");
  // Layout contract per theme.
  using crescent::ToolbarStyle;
  Require((t.toolbar_style == ToolbarStyle::kHidden) == (s.theme.rules == Theme::kAfterglow), l + " toolbar style");
  Require(t.content_inset > 0 && t.content_radius >= 10, l + " content shown as a rounded card");
  Require(t.content_radius <= t.content_inset + 6, l + " card radius stays close to the window curve");
  Require(!t.panel_chamfer && t.panel_radius >= 10, l + " floating panels are rounded (Prism too)");
}
}  // namespace

int main() {
  base::AtExitManager at_exit;
  crescent::LoadShippedThemesForTesting();  // the names, shades and defaults the browser reads at startup
  IndicatorMinima indicator_minimum;
  // 1. Contrast for every preset, both schemes, and custom colours.
  for (Theme theme : crescent::kAllThemes) {
    std::vector<ThemeSettings> variants;
    ThemeSettings base;
    base.theme = theme;
    if (theme == Theme::kPrism) {
      for (auto mode : {crescent::AppearanceMode::kSpectrum, crescent::AppearanceMode::kMono}) {
        base.prism_mode = mode;
        variants.push_back(base);
      }
    } else {
      for (const auto& preset : crescent::ThemePresets(theme)) {
        base.preset = preset.id;
        variants.push_back(base);
      }
      // Arbitrary custom colours, including awkward ones.
      for (uint32_t c : {0xFFFF0000u, 0xFF00FF66u, 0xFF101010u, 0xFFF0F0F0u, 0xFF7A3FD1u}) {
        ThemeSettings custom = base;
        custom.custom1 = c;
        if (theme == Theme::kAfterglow) custom.custom2 = 0xFFFFE08Au;
        variants.push_back(custom);
      }
    }
    for (auto s : variants) {
      for (auto scheme : {crescent::ThemeScheme::kLight, crescent::ThemeScheme::kDark, crescent::ThemeScheme::kAuto}) {
        s.chosen_scheme = scheme;
        for (bool system_dark : {false, true}) CheckTokens(s, system_dark, indicator_minimum);
      }
    }
  }
  for (bool dark : {false, true}) {
    for (bool increased : {false, true}) {
      const auto& minimum = indicator_minimum[dark][increased];
      std::cout << "Sidebar snooze minimum " << minimum.label << " Increase Contrast "
                << (increased ? "on " : "off ") << minimum.ratio << ":1, hovered " << minimum.hovered_label << " " << minimum.hovered_ratio << ":1, Due " << minimum.due_ratio << ":1\n";
    }
  }
  // Prism's own surface: the colour wash, whatever the scheme or the computer's appearance, with no facets, glow or grain.
  {
    using crescent::SidebarFill;
    using crescent::SidebarTexture;
    for (auto mode : {crescent::AppearanceMode::kSpectrum, crescent::AppearanceMode::kMono}) {
      const bool mono = mode == crescent::AppearanceMode::kMono;
      const uint32_t top = mono ? 0xFF1B1D22u : 0xFF1B1732u;
      const uint32_t bottom = mono ? 0xFF111317u : 0xFF0D1C21u;
      // The two row fills, lifted from half way down the wash.
      const uint32_t selected = mono ? 0xFF393B3Fu : 0xFF2E2C59u;
      const uint32_t hovered = mono ? 0xFF222428u : 0xFF202535u;
      for (auto scheme : {crescent::ThemeScheme::kAuto, crescent::ThemeScheme::kLight, crescent::ThemeScheme::kDark}) {
        for (bool system_dark : {false, true}) {
          ThemeSettings s;
          s.prism_mode = mode;
          s.chosen_scheme = scheme;
          for (auto texture : {SidebarTexture::kTheme, SidebarTexture::kSmooth, SidebarTexture::kDots, SidebarTexture::kRipples}) {
            s.chosen_texture = texture;
            const auto t = crescent::ResolveTheme(s, system_dark);
            const std::string l = std::string(mono ? "mono " : "spectrum ") + crescent::SidebarTextureId(texture) + " wash";
            Require(t.dark && t.sidebar_fill == SidebarFill::kGradient && t.sidebar_top == top && t.sidebar_bottom == bottom && !t.sidebar_middle, l + " colours");
            Require(t.glow == 0 && t.grain_alpha == 0 && t.texture == texture && t.frame == crescent::prism::kVoid1, l + " has no glow or grain");
            // Everything drawn on it reads or shows at both ends and half way down.
            for (uint32_t surface : {top, crescent::themecolor::Mix(top, bottom, 0.5), bottom}) {
              Require(Contrast(t.tab_text, surface) >= 7.0 && Contrast(t.text, surface) >= 7.0, l + " tab titles and text");
              Require(Contrast(t.text_dim, surface) >= 4.5 && Contrast(t.icon, surface) >= 7.0, l + " quiet text and icons");
              Require(Contrast(t.tab_selected, surface) >= 1.08, l + " selected tab stands out");
              Require(Contrast(t.tab_hover, surface) >= 1.08 && Contrast(t.separator, surface) >= 1.08, l + " hovered row and hairline show");
            }
            // A hovered row never looks picked, on the wash or on the void that tabs on top sit on.
            for (uint32_t surface : {top, crescent::themecolor::Mix(top, bottom, 0.5), bottom, t.frame}) {
              Require(Contrast(t.tab_selected, surface) > Contrast(t.tab_hover, surface), l + " selected tab is stronger than a hovered one");
            }
            Require(Contrast(t.tab_selected, t.tab_hover) >= 1.1, l + " selected and hovered tabs differ");
            Require(t.tab_selected == selected && t.tab_hover == hovered, l + " row fills " + crescent::themecolor::ToHex(t.tab_selected) + " " + crescent::themecolor::ToHex(t.tab_hover));
            Require(Contrast(t.tab_selected_text, t.tab_selected) >= 7.0, l + " selected tab text");
            if (texture == SidebarTexture::kTheme && scheme == crescent::ThemeScheme::kAuto && system_dark) {
              std::cout << l << ": selected " << crescent::themecolor::ToHex(t.tab_selected) << ", hovered " << crescent::themecolor::ToHex(t.tab_hover) << ", selected/hovered "
                        << Contrast(t.tab_selected, t.tab_hover) << ", selected text " << Contrast(t.tab_selected_text, t.tab_selected);
              for (uint32_t surface : {top, crescent::themecolor::Mix(top, bottom, 0.5), bottom, t.frame}) {
                std::cout << "; on " << crescent::themecolor::ToHex(surface) << " " << Contrast(t.tab_selected, surface) << " / " << Contrast(t.tab_hover, surface);
              }
              std::cout << "\n";
            }
            const auto reduced = crescent::AdjustThemeForAccessibility(t, true, false);
            Require(reduced.sidebar_top == top && reduced.sidebar_bottom == bottom && reduced.sidebar_fill == SidebarFill::kGradient &&
                        reduced.texture == SidebarTexture::kSmooth, l + " under Reduce transparency is the plain wash");
            const auto contrasted = crescent::AdjustThemeForAccessibility(t, false, true);
            Require(contrasted.tab_text == t.text && contrasted.text_dim == t.text && crescent::themecolor::A(contrasted.separator) == 0xA0 &&
                        Contrast(contrasted.tab_selected_text, contrasted.tab_selected) >= 7.0, l + " under Increase contrast");
          }
          // Picking Facets draws the facets over the flat void, as before.
          s.chosen_texture = SidebarTexture::kFacets;
          const auto facets = crescent::ResolveTheme(s, system_dark);
          Require(facets.sidebar_fill == SidebarFill::kFacets && facets.sidebar_top == crescent::prism::kVoid1 && facets.sidebar_bottom == crescent::prism::kVoid1,
                  std::string(mono ? "mono" : "spectrum") + " facets");
        }
      }
    }
  }

  // Afterglow dark keeps the hue quiet: accent saturation is pulled toward grey.
  {
    ThemeSettings dusk;
    dusk.theme = Theme::kAfterglow;
    dusk.preset = "dusk";
    dusk.chosen_scheme = crescent::ThemeScheme::kDark;
    const auto t = crescent::ResolveTheme(dusk, true);
    const uint32_t r = crescent::themecolor::R(t.accent), b = crescent::themecolor::B(t.accent);
    Require(r - b < 0x50, "afterglow dark dusk accent is muted (not bright orange)");
    Require(crescent::themecolor::A(t.glow) <= 40, "afterglow dark glow is faint");
  }

  // A light scheme with a dark command bar (Afterglow) shows the field in
  // the panel's dark mode: that mode's omnibox text must read on the panel.
  for (Theme theme : crescent::kAllThemes) {
    if (!crescent::ThemeHasScheme(theme)) continue;
    for (const auto& preset : crescent::ThemePresets(theme)) {
      ThemeSettings light;
      light.theme = theme;
      light.preset = preset.id;
      light.chosen_scheme = crescent::ThemeScheme::kLight;
      const auto lt = crescent::ResolveTheme(light, false);
      if (crescent::themecolor::Luminance(lt.panel) >= 0.2) continue;
      ThemeSettings dark = light;
      dark.chosen_scheme = crescent::ThemeScheme::kDark;
      const auto dt = crescent::ResolveTheme(dark, true);
      const std::string l = Label(light, false);
      Require(Contrast(dt.text, lt.panel) >= 7.0, l + " command bar field text on dark panel");
      Require(Contrast(dt.text_dim, lt.panel) >= 3.0, l + " command bar placeholder on dark panel");
    }
  }

  // 2. Prefs round-trip, per-theme memory, managed refusal.
  auto registry = base::MakeRefCounted<PrefRegistrySimple>();
  registry->RegisterStringPref(crescent::kAppearanceModePref, crescent::kAppearanceSpectrum);
  registry->RegisterStringPref(crescent::kThemePref, "prism");
  registry->RegisterDictionaryPref(crescent::kThemeOptionsPref);
  auto user = base::MakeRefCounted<InMemoryPrefStore>();
  auto managed = base::MakeRefCounted<InMemoryPrefStore>();
  PrefServiceFactory factory;
  factory.set_user_prefs(user);
  factory.set_managed_prefs(managed);
  auto prefs = factory.Create(registry.get());
  Require(crescent::ReadTheme(prefs.get()) == crescent::ThemeRef(Theme::kPrism), "default theme is Prism");
  ThemeSettings glow;
  glow.theme = Theme::kAfterglow;
  glow.preset = "tide";
  glow.custom1 = 0xFF336699u;
  glow.chosen_grain = 30;
  glow.chosen_glow = 90;
  glow.chosen_scheme = crescent::ThemeScheme::kDark;
  Require(crescent::WriteThemeSettings(prefs.get(), glow), "write afterglow");
  auto read = crescent::ReadThemeSettings(prefs.get());
  read.prism_mode = glow.prism_mode;
  Require(read == glow, "afterglow settings round-trip");
  ThemeSettings eclipse;
  eclipse.theme = Theme::kEclipse;
  eclipse.preset = "lime";
  Require(crescent::WriteThemeSettings(prefs.get(), eclipse), "write eclipse");
  Require(crescent::ReadTheme(prefs.get()) == crescent::ThemeRef(Theme::kEclipse), "theme switched to eclipse");
  Require(crescent::ReadThemeSettings(prefs.get(), Theme::kAfterglow).grain() == 30,
          "afterglow customizations kept while another theme is active");
  user->SetValue(crescent::kThemePref, base::Value("not-a-theme"), 0);
  // A name a folder could have is a theme that is not on this computer: drawn as Prism, and kept as itself.
  Require(crescent::ReadTheme(prefs.get()) == crescent::ThemeRef("not-a-theme", Theme::kPrism, ""), "unknown theme falls back to Prism");
  managed->SetValue(crescent::kThemePref, base::Value("lumen"), 0);
  Require(!crescent::WriteThemeSettings(prefs.get(), glow), "managed theme refuses writes");
  Require(crescent::ReadTheme(prefs.get()) == crescent::ThemeRef(Theme::kLumen), "managed theme wins");
  managed->RemoveValue(crescent::kThemePref, 0);
  // Bad stored values never crash and clamp.
  base::DictValue bad;
  bad.Set("preset", "nope");
  bad.Set("custom1", "#zzzzzz");
  bad.Set("grain", 900);
  auto parsed = crescent::ThemeSettingsFromDict(Theme::kAfterglow, &bad);
  Require(parsed.preset.empty() && !parsed.custom1 && parsed.grain() == 100, "bad stored values ignored/clamped");

  // 3. Seeds: unique per colour identity, stable, grain/glow do not matter.
  std::set<uint32_t> seeds;
  for (Theme theme : crescent::kAllThemes) {
    ThemeSettings s;
    s.theme = theme;
    if (theme == Theme::kPrism) {
      seeds.insert(crescent::RegisterThemeSeed(s));
      s.prism_mode = crescent::AppearanceMode::kMono;
      seeds.insert(crescent::RegisterThemeSeed(s));
      continue;
    }
    for (const auto& preset : crescent::ThemePresets(theme)) {
      s.preset = preset.id;
      for (auto scheme : {crescent::ThemeScheme::kLight, crescent::ThemeScheme::kDark}) {
        s.chosen_scheme = ThemeHasScheme(theme) ? scheme : crescent::ThemeScheme::kAuto;
        seeds.insert(crescent::RegisterThemeSeed(s));
      }
    }
  }
  // Prism has two modes. Afterglow and Meridian have light and dark schemes.
  const size_t expected_seeds = 2 + 2 * crescent::ThemePresets(Theme::kAfterglow).size() +
      crescent::ThemePresets(Theme::kLumen).size() + crescent::ThemePresets(Theme::kEclipse).size() +
      2 * crescent::ThemePresets(Theme::kMeridian).size();
  Require(seeds.size() == expected_seeds, "one seed per colour identity");
  ThemeSettings again;
  again.theme = Theme::kAfterglow;
  again.preset = "rose";
  const uint32_t first = crescent::RegisterThemeSeed(again);
  again.chosen_grain = 3;
  again.chosen_glow = 97;
  Require(crescent::RegisterThemeSeed(again) == first, "grain and glow share the seed");
  Require(crescent::ThemeSettingsForSeed(first)->preset == "rose", "seed resolves to its settings");
  Require(!crescent::ThemeSettingsForSeed(0xFF123456u), "unknown seed is ignored");

  // 4. Import preselection.
  Require(crescent::ThemeForImportSources(true, false) == Theme::kAfterglow, "Arc -> Afterglow");
  Require(crescent::ThemeForImportSources(false, true) == Theme::kMeridian, "Dia -> Meridian");
  Require(crescent::ThemeForImportSources(true, true) == Theme::kAfterglow, "Arc wins over Dia");
  Require(!crescent::ThemeForImportSources(false, false), "no import, no preselection");

  if (failures) {
    std::cerr << failures << " of " << checks << " checks failed\n";
    return 1;
  }
  std::cout << "THEME_TOKENS_PASS " << checks << " checks\n";

  // Page frame: the margin stays unless edge to edge; corners only on a card.
  {
    using crescent::PageFrame;
    CHECK(crescent::ParsePageFrame(0) == PageFrame::kCard);
    CHECK(crescent::ParsePageFrame(1) == PageFrame::kSquare);
    CHECK(crescent::ParsePageFrame(2) == PageFrame::kEdge);
    CHECK(crescent::ParsePageFrame(7) == PageFrame::kCard);
    CHECK(crescent::PageFrameInset(PageFrame::kCard, 6) == 6);
    CHECK(crescent::PageFrameInset(PageFrame::kSquare, 6) == 6);
    CHECK(crescent::PageFrameInset(PageFrame::kEdge, 6) == 0);
    CHECK(crescent::PageFrameRadius(PageFrame::kCard, 10) == 10);
    CHECK(crescent::PageFrameRadius(PageFrame::kSquare, 10) == 0);
    CHECK(crescent::PageFrameRadius(PageFrame::kEdge, 10) == 0);
    // Named colour slots: what each colour of a look paints, for every theme
    // in light and dark.
    {
      auto names_of = [](const std::vector<crescent::ColourSlot>& slots) {
        std::vector<std::string> names;
        for (const auto& slot : slots) names.push_back(slot.name);
        return names;
      };
      for (crescent::Theme theme : crescent::kAllThemes) {
        for (auto scheme : {crescent::ThemeScheme::kLight, crescent::ThemeScheme::kDark}) {
          crescent::ThemeSettings look;
          look.theme = theme;
          look.chosen_scheme = scheme;
          look.space_look = true;
          for (const int strength : {0, 1, 60}) {
            look.chosen_glow = strength;
            const crescent::ThemeTokens tokens = crescent::ResolveTheme(look, scheme == crescent::ThemeScheme::kDark);
            const auto slots = crescent::NamedColourSlots(tokens);
            std::vector<std::string> expected;
            if (crescent::themeslots::Opaque(tokens.sidebar_top) == crescent::themeslots::Opaque(tokens.sidebar_bottom)) {
              expected = {"Sidebar"};
            } else {
              expected = {"Sidebar top", "Sidebar bottom"};
            }
            if (tokens.glow >> 24) expected.push_back("Glow");
            for (const char* name : {"Accent", "Selected tab", "Page frame"}) expected.push_back(name);
            CHECK(names_of(slots) == expected);
            for (const auto& slot : slots) {
              CHECK_EQ(slot.hex.size(), 7u);
              CHECK_EQ(slot.color >> 24, 0xFFu);
              CHECK_EQ(slot.hex, crescent::themecolor::ToHex(slot.color));
              // Only Lumen's and Eclipse's accent is read straight from the chosen colour.
              CHECK_EQ(slot.sets_space_colour,
                       slot.name == "Accent" && (theme == crescent::Theme::kLumen || theme == crescent::Theme::kEclipse));
              if (slot.name == "Accent") CHECK_EQ(slot.color, crescent::themeslots::Opaque(tokens.accent));
              if (slot.name == "Selected tab") CHECK_EQ(slot.color, crescent::themeslots::Opaque(tokens.tab_selected));
              if (slot.name == "Page frame") CHECK_EQ(slot.color, crescent::themeslots::Opaque(tokens.frame));
            }
          }
        }
      }
      // A glow shows as it paints: its colour at its strength over the sidebar's bottom, and not at all
      // when it has none (also what Reduce Transparency leaves).
      crescent::ThemeTokens flat;
      flat.sidebar_top = flat.sidebar_bottom = crescent::PrismRGB(0x10, 0x10, 0x10);
      flat.glow = 0;
      auto flat_slots = crescent::NamedColourSlots(flat);
      CHECK_EQ(flat_slots.front().name, std::string("Sidebar"));
      for (const auto& slot : flat_slots) CHECK(slot.name != "Glow" && slot.name != "Sidebar top");
      flat.sidebar_bottom = crescent::PrismRGB(0x20, 0x10, 0x10);
      flat.glow = 0x80FFAA33u;  // about half strength
      flat_slots = crescent::NamedColourSlots(flat);
      CHECK_EQ(flat_slots[0].name, std::string("Sidebar top"));
      CHECK_EQ(flat_slots[0].hex, std::string("#101010"));
      CHECK_EQ(flat_slots[1].name, std::string("Sidebar bottom"));
      CHECK_EQ(flat_slots[2].name, std::string("Glow"));
      CHECK_EQ(flat_slots[2].hex, std::string("#905d22"));  // (0x20,0x10,0x10) 50% toward (0xFF,0xAA,0x33)
      CHECK(crescent::SameSlotNames(flat_slots, flat_slots));
      auto other = flat_slots;
      other[0].color = 0xFF000000u;
      CHECK(crescent::SameSlotNames(flat_slots, other));  // colours may differ
      other.pop_back();
      CHECK(!crescent::SameSlotNames(flat_slots, other));
      std::cout << "COLOUR_SLOTS_PASS\n";
    }
    // Sidebar: Favorites per row fit the sidebar; unloaded tabs dim only when asked.
    CHECK_EQ(crescent::ParseFavoriteColumns(3), 3);
    CHECK_EQ(crescent::ParseFavoriteColumns(4), 4);
    // Five and six (a Profile from before the cap) and anything larger read as four.
    for (const int old : {5, 6, 7, 100}) CHECK_EQ(crescent::ParseFavoriteColumns(old), 4);
    CHECK_EQ(crescent::ParseFavoriteColumns(2), crescent::kDefaultFavoriteColumns);
    CHECK_EQ(crescent::ParseFavoriteColumns(-1), crescent::kDefaultFavoriteColumns);
    CHECK_EQ(crescent::FavoriteColumns(4, false, 216, 4, 32), 4);
    CHECK_EQ(crescent::FavoriteColumns(6, false, 216, 4, 32), 4);   // capped at four
    CHECK_EQ(crescent::FavoriteColumns(4, false, 140, 4, 32), 4);   // narrow: tiles keep their minimum
    CHECK_EQ(crescent::FavoriteColumns(4, false, 139, 4, 32), 3);
    CHECK_EQ(crescent::FavoriteColumns(4, false, 20, 4, 32), 1);    // never fewer than one
    CHECK_EQ(crescent::FavoriteColumns(4, true, 216, 4, 32), 1);    // collapsed: one per row
    CHECK_EQ(crescent::FavoriteColumns(9, false, 216, 4, 32), 4);   // not a choice: the default
    CHECK_EQ(crescent::FavoriteColumns(3, false, 0, 4, 32), 3);     // width unknown: as stored
    // What counts as not loaded; a split view's page only when the whole split
    // view is closed.
    CHECK(crescent::TabIsUnloaded(false, false, true, false, false, false));   // a pin kept unloaded
    CHECK(crescent::TabIsUnloaded(false, false, false, true, false, false));   // stashed
    CHECK(crescent::TabIsUnloaded(false, false, false, false, true, false));   // put to sleep
    CHECK(crescent::TabIsUnloaded(false, false, false, false, false, true));   // restored, waiting
    CHECK(!crescent::TabIsUnloaded(false, false, false, false, false, false)); // loaded
    CHECK(!crescent::TabIsUnloaded(true, false, true, true, true, true));      // a split with a page open
    CHECK(crescent::TabIsUnloaded(true, true, false, false, false, false));    // a closed split view
    CHECK_EQ(crescent::UnloadedTabAlpha(false, true, false), 255);
    CHECK_EQ(crescent::UnloadedTabAlpha(true, false, false), 255);
    CHECK_EQ(crescent::UnloadedTabAlpha(true, true, true), 255);
    CHECK_EQ(crescent::UnloadedTabAlpha(true, true, false), crescent::kDimmedTabAlpha);
    // Row size, spacing and the edge: three choices each, anything else the default.
    CHECK_EQ(crescent::TabRowHeightFor(0), 30);
    CHECK_EQ(crescent::TabRowHeightFor(1), 34);   // Arc's row, as it has been
    CHECK_EQ(crescent::TabRowHeightFor(2), 40);
    CHECK_EQ(crescent::TabRowHeightFor(7), 34);
    CHECK_EQ(crescent::TabRowHeightFor(-1), 34);
    CHECK_EQ(crescent::PinnedRowHeightFor(1), 32);   // two shorter
    CHECK_EQ(crescent::PinnedRowHeightFor(0), 28);
    CHECK_EQ(crescent::TabRowGapFor(0), 0);
    CHECK_EQ(crescent::TabRowGapFor(1), 2);       // as it has been
    CHECK_EQ(crescent::TabRowGapFor(2), 6);
    CHECK_EQ(crescent::TabRowGapFor(3), 2);
    CHECK(crescent::SidebarOnRight(1) && !crescent::SidebarOnRight(0) && !crescent::SidebarOnRight(2) && !crescent::SidebarOnRight(-1));
    CHECK(crescent::kDefaultTabScale == 1 && crescent::kDefaultTabSpacing == 1 && crescent::kDefaultSidebarSide == 0);
    // The metrics every row reads: the default is the sidebar as it was, and setting them reports a change once.
    CHECK(crescent::SidebarRowHeight() == 34 && crescent::SidebarPinnedHeight() == 32 && crescent::SidebarRowGap() == 2 &&
          !crescent::SidebarIsOnRight());
    CHECK(!crescent::SetSidebarMetrics(1, 1, 0));   // nothing changed
    CHECK(crescent::SetSidebarMetrics(2, 0, 1));
    CHECK(crescent::SidebarRowHeight() == 40 && crescent::SidebarPinnedHeight() == 38 && crescent::SidebarRowGap() == 0 &&
          crescent::SidebarIsOnRight());
    CHECK(!crescent::SetSidebarMetrics(2, 0, 1));
    CHECK(crescent::SetSidebarMetrics(99, -4, 5));   // not choices: back to the defaults
    CHECK(crescent::SidebarRowHeight() == 34 && crescent::SidebarRowGap() == 2 && !crescent::SidebarIsOnRight());
    // A window builds its rows with its own metrics for a moment; the shared ones come back after.
    {
      CHECK(crescent::SetSidebarMetrics(0, 2, 1));  // another Profile's window is in front: compact, roomy, right
      const crescent::SidebarMetrics own{40, 38, 0, false};
      {
        crescent::ScopedSidebarMetrics scope(own);
        CHECK(crescent::SidebarRowHeight() == 40 && crescent::SidebarRowGap() == 0 && !crescent::SidebarIsOnRight());
      }
      CHECK(crescent::SidebarRowHeight() == 30 && crescent::SidebarRowGap() == 6 && crescent::SidebarIsOnRight());
      CHECK(crescent::CurrentSidebarMetrics() == (crescent::SidebarMetrics{30, 28, 6, true}));
      CHECK(crescent::SetSidebarMetrics(1, 1, 0));
    }
    // The metrics a Profile's settings make, without touching the shared ones; and which window may set the shared ones.
    CHECK(crescent::SidebarMetricsFor(0, 2, 1) == (crescent::SidebarMetrics{30, 28, 6, true}));
    CHECK(crescent::SidebarMetricsFor(99, -4, 5) == (crescent::SidebarMetrics{34, 32, 2, false}));
    CHECK(crescent::MaySetSharedSidebarMetrics(true, true, false));    // it has just come to the front
    CHECK(crescent::MaySetSharedSidebarMetrics(false, false, false));  // nothing is in front yet
    CHECK(crescent::MaySetSharedSidebarMetrics(false, true, true));    // another window of the Profile in front
    CHECK(!crescent::MaySetSharedSidebarMetrics(false, true, false));  // a window of another Profile is told: it leaves them alone
    std::cout << "TAB_APPEARANCE_PASS\n";
    // Default zoom: Chromium's exact steps (67% is 2/3), and a default set
    // elsewhere listed as it is, in order.
    const auto steps = crescent::PageZoomChoices(1.0);
    CHECK_EQ(steps.size(), crescent::kPageZoomFactors.size());
    CHECK_EQ(steps.front(), 2.0 / 3.0);
    CHECK_EQ(crescent::PageZoomPercent(steps.front()), 67);
    CHECK_EQ(*crescent::PageZoomIndex(steps, 1.25), 6u);
    CHECK_EQ(*crescent::PageZoomIndex(steps, 0.6667), 0u);
    CHECK_EQ(crescent::PageZoomChoices(0.6667).size(), steps.size());
    const auto with_half = crescent::PageZoomChoices(0.5);
    CHECK_EQ(with_half.size(), steps.size() + 1);
    CHECK_EQ(*crescent::PageZoomIndex(with_half, 0.5), 0u);
    const auto with_third = crescent::PageZoomChoices(1.33);
    CHECK_EQ(*crescent::PageZoomIndex(with_third, 1.33), 7u);
    CHECK_EQ(crescent::PageZoomPercent(1.33), 133);
    CHECK_EQ(*crescent::PageZoomIndex(crescent::PageZoomChoices(3.0), 3.0), steps.size());
    CHECK_EQ(crescent::PageZoomChoices(0).size(), steps.size());
    CHECK(!crescent::PageZoomIndex(steps, 0.5));
    // 0.67 (an earlier build's 67%) sits beside 2/3 and is shown in tenths.
    const auto with_067 = crescent::PageZoomChoices(0.67);
    CHECK_EQ(with_067.size(), steps.size() + 1);
    CHECK_EQ(*crescent::PageZoomIndex(with_067, 0.67), 1u);
    CHECK(crescent::PageZoomNeedsTenths(with_067, 0));
    CHECK(crescent::PageZoomNeedsTenths(with_067, 1));
    CHECK(!crescent::PageZoomNeedsTenths(with_067, 2));
    CHECK_EQ(crescent::PageZoomTenths(0.67), 670);
    CHECK_EQ(crescent::PageZoomTenths(2.0 / 3.0), 667);
    CHECK(!crescent::PageZoomNeedsTenths(steps, 0));
    std::cout << "PAGE_FRAME_PASS\n";
  }

  // Space theme editor Undo and Shuffle (crescent/look_history.h).
  {
    using crescent::LookHistory;
    using crescent::LookSource;
    using crescent::LookStep;
    auto step = [](int glow, bool own) {
      crescent::ThemeSettings s;
      s.theme = crescent::Theme::kAfterglow;
      s.chosen_glow = glow;
      return LookStep{s, own};
    };
    const base::TimeTicks t0 = base::TimeTicks() + base::Seconds(100);
    LookHistory history;
    CHECK(!history.CanUndo());
    CHECK(!history.Undo());
    // A drag is one step, however many changes it makes.
    history.BeginGesture();
    for (int i = 0; i < 10; ++i) history.Record(step(i, i > 0), LookSource::kField, t0 + base::Seconds(i));
    history.EndGesture();
    CHECK_EQ(history.size(), 1u);
    // A second drag of the same control is another step.
    history.BeginGesture();
    history.Record(step(10, true), LookSource::kField, t0 + base::Seconds(11));
    history.Record(step(11, true), LookSource::kField, t0 + base::Seconds(12));
    history.EndGesture();
    CHECK_EQ(history.size(), 2u);
    // Keyboard steps merge while they come quickly, and not after a pause.
    history.Record(step(20, true), LookSource::kGlow, t0 + base::Seconds(20));
    history.Record(step(21, true), LookSource::kGlow, t0 + base::Seconds(20) + base::Milliseconds(300));
    history.Record(step(22, true), LookSource::kGlow, t0 + base::Seconds(20) + base::Milliseconds(600));
    CHECK_EQ(history.size(), 3u);
    history.Record(step(23, true), LookSource::kGlow, t0 + base::Seconds(22));
    CHECK_EQ(history.size(), 4u);
    // Another control, or a one-off change, is its own step.
    history.Record(step(30, true), LookSource::kGrain, t0 + base::Seconds(22) + base::Milliseconds(100));
    history.Record(step(31, true), LookSource::kOther, t0 + base::Seconds(22) + base::Milliseconds(200));
    history.Record(step(32, true), LookSource::kOther, t0 + base::Seconds(22) + base::Milliseconds(300));
    CHECK_EQ(history.size(), 7u);
    // Undo goes back in order, to the look before each step, own or not.
    CHECK(*history.Undo() == step(32, true));
    CHECK(*history.Undo() == step(31, true));
    CHECK(*history.Undo() == step(30, true));
    CHECK(*history.Undo() == step(23, true));
    CHECK(*history.Undo() == step(20, true));
    CHECK(*history.Undo() == step(10, true));
    CHECK(*history.Undo() == step(0, false));
    CHECK(!history.CanUndo());
    // After an Undo, the next keyboard step is a new step.
    history.Record(step(40, true), LookSource::kGlow, t0 + base::Seconds(30));
    history.Undo();
    history.Record(step(41, true), LookSource::kGlow, t0 + base::Seconds(30) + base::Milliseconds(100));
    CHECK_EQ(history.size(), 1u);
    history.Undo();
    // At most 40 steps: the oldest go first.
    for (int i = 0; i < 45; ++i) history.Record(step(i, true), LookSource::kOther, t0 + base::Seconds(40 + i));
    CHECK_EQ(history.size(), crescent::kLookHistoryLimit);
    for (size_t i = 0; i + 1 < crescent::kLookHistoryLimit; ++i) history.Undo();
    CHECK(*history.Undo() == step(5, true));

    // A step keeps the Space record's colours; saving puts back a step's
    // colours on Undo unless the look chooses its own.
    {
      base::DictValue record;
      record.Set("color", "#3366ff");
      const crescent::SpaceColors arc = crescent::ReadSpaceColors(record);
      CHECK(arc.color == std::optional<std::string>("#3366ff") && !arc.color2);
      crescent::ThemeSettings shuffled;
      shuffled.theme = crescent::Theme::kAfterglow;
      shuffled.custom1 = crescent::PrismRGB(0x11, 0x22, 0x33);
      shuffled.custom2 = crescent::PrismRGB(0x44, 0x55, 0x66);
      crescent::WriteSpaceColors(record, shuffled, nullptr);
      CHECK(*record.FindString("color") == "#112233" && *record.FindString("color2") == "#445566");
      // Undo to following the Profile: the Arc colour comes back, color2 goes.
      crescent::WriteSpaceColors(record, std::nullopt, &arc);
      CHECK(*record.FindString("color") == "#3366ff" && !record.FindString("color2"));
      // A preset look (no chosen colours) without a step to restore keeps them.
      crescent::ThemeSettings preset;
      preset.theme = crescent::Theme::kAfterglow;
      crescent::WriteSpaceColors(record, preset, nullptr);
      CHECK(*record.FindString("color") == "#3366ff");
      // Restoring a step that had no colours removes them.
      const crescent::SpaceColors none;
      crescent::WriteSpaceColors(record, preset, &none);
      CHECK(!record.FindString("color") && !record.FindString("color2"));
      // Chosen colours win over a step's.
      crescent::WriteSpaceColors(record, shuffled, &arc);
      CHECK(*record.FindString("color") == "#112233");
      // The editor's colours after a change: a look's chosen colours, else
      // the ones the Space had.
      const crescent::SpaceColors after = crescent::ColorsWithLook(arc, shuffled);
      CHECK(after.color == std::optional<std::string>("#112233") &&
            after.color2 == std::optional<std::string>("#445566"));
      CHECK(crescent::ColorsWithLook(arc, preset) == arc);
      crescent::ThemeSettings one = shuffled;
      one.custom2.reset();
      CHECK(!crescent::ColorsWithLook(arc, one).color2);
    }

    // The colour field's corners.
    CHECK_EQ(crescent::FieldColor(0, 0), crescent::PrismRGB(0xDC, 0x09, 0x09));
    CHECK(crescent::themecolor::Luminance(crescent::FieldColor(0.5, 1)) > 0.6);

    // Shuffle: the same theme and scheme, new colours, values in range,
    // replayable; Prism becomes Afterglow; one colour outside Afterglow.
    crescent::ThemeSettings lumen;
    lumen.theme = crescent::Theme::kLumen;
    lumen.chosen_scheme = crescent::ThemeScheme::kDark;
    std::set<uint32_t> colours;
    int two = 0;
    for (uint64_t seed = 1; seed <= 200; ++seed) {
      const auto a = crescent::ShuffledLook(lumen, seed);
      CHECK(a == crescent::ShuffledLook(lumen, seed));
      CHECK(a.theme == crescent::ThemeRef(crescent::Theme::kLumen));
      CHECK(a.scheme() == crescent::ThemeScheme::kDark);
      CHECK(a.custom1 && !a.custom2);
      CHECK(a.glow() >= 30 && a.glow() <= 90 && a.grain() >= 0 && a.grain() <= 70);
      colours.insert(*a.custom1);
      crescent::ThemeSettings prism;
      const auto b = crescent::ShuffledLook(prism, seed);
      CHECK(b.theme == crescent::ThemeRef(crescent::Theme::kAfterglow));
      if (b.custom2) ++two;
      // Text stays readable on any shuffled sidebar.
      for (bool dark : {false, true}) {
        const auto tokens = crescent::ResolveTheme(b, dark);
        CHECK_GE(crescent::themecolor::Contrast(tokens.sidebar_top, tokens.text), 4.5);
      }
    }
    CHECK_GT(colours.size(), 150u);
    CHECK(two > 80 && two < 160);
    // Every theme's shuffled looks pass the token checks (text on both ends
    // of the sidebar, tabs, toolbar, panels), light and dark.
    const int failures_before = failures;
    for (crescent::Theme theme : crescent::kAllThemes) {
      for (auto scheme : {crescent::ThemeScheme::kAuto, crescent::ThemeScheme::kLight, crescent::ThemeScheme::kDark}) {
        crescent::ThemeSettings start;
        start.theme = theme;
        start.chosen_scheme = scheme;
        for (uint64_t seed = 1; seed <= 40; ++seed) {
          crescent::ThemeSettings look = crescent::ShuffledLook(start, seed);
          look.space_look = true;
          for (bool dark : {false, true}) CheckTokens(look, dark, indicator_minimum);
        }
      }
    }
    CHECK_EQ(failures, failures_before);
    std::cout << "LOOK_HISTORY_PASS\n";
  }
  return 0;
}
