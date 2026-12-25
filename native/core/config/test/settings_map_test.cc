// Copyright 2026 Crescent Authors. MIT License.
// Tests for the settings map (settings_map.h): every key in words maps to the right preference value and back, wrong values and unknown keys give warnings that
// leave the other keys alone, the shipped default file parses and sets nothing, and the map agrees with the preferences the browser registers.
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "native/core/config/settings_map.h"

using namespace crescent::config;

namespace {

int g_checks = 0, g_failures = 0;
const char* g_section = "";

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAIL [%s] %s\n", g_section, what.c_str());
  }
}
void CheckEq(const std::string& got, const std::string& want, const std::string& what) {
  Check(got == want, what + ": got \"" + got + "\", want \"" + want + "\"");
}

Value ParseOrDie(const std::string& text) {
  ParseResult result = Parse(text);
  if (!result.ok) {
    std::fprintf(stderr, "test document does not parse: %s\n", result.error.message.c_str());
    ++g_failures;
  }
  return result.value;
}

const ResolvedSetting* Find(const SettingsResolved& resolved, const char* pref) {
  for (const ResolvedSetting& setting : resolved.settings) {
    if (std::string(setting.spec->pref) == pref) return &setting;
  }
  return nullptr;
}

void TheMapItself() {
  g_section = "the map";
  Check(AllSettings().size() == 26, "26 covered settings");
  std::set<std::string> paths, prefs;
  for (const SettingSpec& spec : AllSettings()) {
    Check(paths.insert(SettingPath(spec)).second, "path unique: " + SettingPath(spec));
    Check(prefs.insert(spec.pref).second, "pref unique: " + std::string(spec.pref));
    Check(FindSetting(spec.section, spec.key) == &spec, "found by key");
    Check(FindSettingByPref(spec.pref) == &spec, "found by pref");
    if (spec.kind == SettingKind::kChoiceInteger) Check(spec.words.size() == spec.numbers.size(), "a word for every number: " + SettingPath(spec));
    // The words are lowercase letters and underscores, nothing else (no spaces, no digits, no capitals).
    for (const char* word : spec.words) {
      const std::string w = word;
      bool plain = !w.empty();
      for (char c : w) plain = plain && ((c >= 'a' && c <= 'z') || c == '_');
      Check(plain, "word is lowercase letters: " + w);
    }
    // Every key and section is lowercase letters and underscores too.
    for (const std::string& name : {std::string(spec.section), std::string(spec.key)}) {
      bool plain = !name.empty();
      for (char c : name) plain = plain && ((c >= 'a' && c <= 'z') || c == '_');
      Check(plain, "name is lowercase letters and underscores: " + name);
    }
    if (spec.kind == SettingKind::kText) Check(std::string(spec.text_hint).size() > 10, "a text setting says what to write: " + SettingPath(spec));
  }
  Check(FindSetting("appearance", "nope") == nullptr, "unknown key");
  Check(FindSetting("nope", "mode") == nullptr, "unknown section");
  // "Sync my customizations" is a click in Settings and never a line of a file: no key has the name, and none leads to the preference.
  Check(FindSetting("sync", "customizations") == nullptr && FindSettingByPref("crescent.sync.customizations") == nullptr, "no file switches entry sync on");
  Check(FindSettingByPref("crescent.nope") == nullptr, "unknown pref");
  // The table, in words
  struct Row { const char* path; const char* pref; };
  const Row rows[] = {{"appearance.mode", "crescent.appearance.mode"},
                      {"appearance.page_frame", "crescent.appearance.page_frame"},
                      {"appearance.favorite_columns", "crescent.appearance.favorite_columns"},
                      {"appearance.dim_unloaded", "crescent.appearance.dim_unloaded"},
                      {"appearance.tab_size", "crescent.appearance.tab_scale"},
                      {"appearance.tab_spacing", "crescent.appearance.tab_spacing"},
                      {"sidebar.side", "crescent.appearance.sidebar_side"},
                      {"sidebar.edge_reveal", "crescent.sidebar_edge_reveal"},
                      {"peek.shift_click", "crescent.peek.shift_click"},
                      {"peek.leaving_pins", "crescent.peek.leaving_pins"},
                      {"peek.new_tabs", "crescent.peek.new_tabs"},
                      {"peek.size", "crescent.peek.size"},
                      {"peek.dim", "crescent.peek.dim"},
                      {"little_crescent.open_links", "crescent.quick_window"},
                      {"little_crescent.idle_minutes", "crescent.quick_window_idle_minutes"},
                      {"little_crescent.hotkey", "crescent.quick_window_hotkey"},
                      {"little_crescent.remember_site_space", "crescent.quick_window_remember_site"},
                      {"search.suggestions", "search.suggest_enabled"},
                      {"search.hide_ai_overviews", "crescent.search.hide_ai_overviews"},
                      {"search.hide_ai_other_engines", "crescent.search.hide_ai_other_engines"},
                      {"search.safe_search", "crescent.search.safe_search"},
                      {"search.private_engine", "crescent.search.private_engine"},
                      {"content_blocking.ads_and_trackers", "crescent.content_blocking.ads_and_trackers"},
                      {"content_blocking.cookie_banners", "crescent.content_blocking.cookie_banners"},
                      {"sync.themes", "crescent.sync.themes"},
                      {"scripts.control", "crescent.control.enabled"}};
  for (size_t i = 0; i < std::size(rows); ++i) {
    CheckEq(SettingPath(AllSettings()[i]), rows[i].path, "path " + std::to_string(i));
    CheckEq(AllSettings()[i].pref, rows[i].pref, "pref " + std::to_string(i));
  }
  CheckEq(AllowedValues(*FindSetting("appearance", "tab_size")), "compact, default or large", "allowed words");
  CheckEq(AllowedValues(*FindSetting("sidebar", "side")), "left or right", "two words");
  CheckEq(AllowedValues(*FindSetting("appearance", "mode")), "spectrum or mono", "mode words");
  CheckEq(AllowedValues(*FindSetting("appearance", "page_frame")), "rounded, square or edge", "frame words");
  CheckEq(AllowedValues(*FindSetting("appearance", "favorite_columns")), "3, 4, 5 or 6", "numbers");
  CheckEq(AllowedValues(*FindSetting("appearance", "dim_unloaded")), "true or false", "bool");
  CheckEq(AllowedValues(*FindSetting("peek", "size")), "compact, standard or large", "peek size words");
  CheckEq(AllowedValues(*FindSetting("peek", "dim")), "off, light, standard or strong", "peek dim words");
  CheckEq(AllowedValues(*FindSetting("little_crescent", "idle_minutes")), "0, 10, 60 or 720", "idle minutes");
  CheckEq(AllowedValues(*FindSetting("little_crescent", "hotkey")), "off, control_option_space or control_option_command_space", "hotkey words");
  CheckEq(AllowedValues(*FindSetting("search", "private_engine")), "a search engine's keyword in quotes (\"\" for the default engine)", "text hint");
  // Scopes: only the two blocking switches and theme sync are browser-wide.
  const auto local = SettingsOfScope(SettingScope::kLocalState);
  Check(local.size() == 4 && SettingPath(*local[0]) == "content_blocking.ads_and_trackers" && SettingPath(*local[1]) == "content_blocking.cookie_banners" &&
            SettingPath(*local[2]) == "sync.themes" && SettingPath(*local[3]) == "scripts.control",
        "three Local State settings");
  Check(SettingsOfScope(SettingScope::kProfile).size() == 22, "22 Profile settings");
  for (const SettingSpec& spec : AllSettings())
    Check((spec.scope == SettingScope::kLocalState) == (std::string(spec.section) == "content_blocking" || std::string(spec.section) == "sync" ||
                                                          std::string(spec.section) == "scripts"),
          "scope of " + SettingPath(spec));
}

void WordsToPrefsAndBack() {
  g_section = "conversion";
  struct Case { const char* section; const char* key; const char* toml; PrefValue pref; };
  const Case cases[] = {
      {"appearance", "mode", "\"spectrum\"", PrefValue::String("spectrum")},
      {"appearance", "mode", "\"mono\"", PrefValue::String("mono")},
      {"appearance", "page_frame", "\"rounded\"", PrefValue::Integer(0)},
      {"appearance", "page_frame", "\"square\"", PrefValue::Integer(1)},
      {"appearance", "page_frame", "\"edge\"", PrefValue::Integer(2)},
      {"appearance", "favorite_columns", "3", PrefValue::Integer(3)},
      {"appearance", "favorite_columns", "6", PrefValue::Integer(6)},
      {"appearance", "dim_unloaded", "true", PrefValue::Bool(true)},
      {"appearance", "dim_unloaded", "false", PrefValue::Bool(false)},
      {"appearance", "tab_size", "\"compact\"", PrefValue::Integer(0)},
      {"appearance", "tab_size", "\"default\"", PrefValue::Integer(1)},
      {"appearance", "tab_size", "\"large\"", PrefValue::Integer(2)},
      {"appearance", "tab_spacing", "\"tight\"", PrefValue::Integer(0)},
      {"appearance", "tab_spacing", "\"default\"", PrefValue::Integer(1)},
      {"appearance", "tab_spacing", "\"roomy\"", PrefValue::Integer(2)},
      {"sidebar", "side", "\"left\"", PrefValue::Integer(0)},
      {"sidebar", "side", "\"right\"", PrefValue::Integer(1)},
      {"sidebar", "edge_reveal", "true", PrefValue::Bool(true)},
      {"sidebar", "edge_reveal", "false", PrefValue::Bool(false)},
      {"peek", "shift_click", "false", PrefValue::Bool(false)},
      {"peek", "leaving_pins", "true", PrefValue::Bool(true)},
      {"peek", "size", "\"compact\"", PrefValue::Integer(0)},
      {"peek", "size", "\"standard\"", PrefValue::Integer(1)},
      {"peek", "size", "\"large\"", PrefValue::Integer(2)},
      {"peek", "dim", "\"off\"", PrefValue::Integer(0)},
      {"peek", "dim", "\"light\"", PrefValue::Integer(1)},
      {"peek", "dim", "\"standard\"", PrefValue::Integer(2)},
      {"peek", "dim", "\"strong\"", PrefValue::Integer(3)},
      {"little_crescent", "open_links", "false", PrefValue::Bool(false)},
      {"little_crescent", "idle_minutes", "0", PrefValue::Integer(0)},
      {"little_crescent", "idle_minutes", "10", PrefValue::Integer(10)},
      {"little_crescent", "idle_minutes", "60", PrefValue::Integer(60)},
      {"little_crescent", "idle_minutes", "720", PrefValue::Integer(720)},
      {"little_crescent", "hotkey", "\"off\"", PrefValue::Integer(0)},
      {"little_crescent", "hotkey", "\"control_option_space\"", PrefValue::Integer(1)},
      {"little_crescent", "hotkey", "\"control_option_command_space\"", PrefValue::Integer(2)},
      {"little_crescent", "remember_site_space", "false", PrefValue::Bool(false)},
      {"search", "suggestions", "false", PrefValue::Bool(false)},
      {"search", "hide_ai_overviews", "true", PrefValue::Bool(true)},
      {"search", "hide_ai_other_engines", "true", PrefValue::Bool(true)},
      {"search", "safe_search", "true", PrefValue::Bool(true)},
      {"search", "private_engine", "\"duckduckgo.com\"", PrefValue::String("duckduckgo.com")},
      {"search", "private_engine", "\"\"", PrefValue::String("")},
      {"content_blocking", "ads_and_trackers", "false", PrefValue::Bool(false)},
      {"content_blocking", "cookie_banners", "false", PrefValue::Bool(false)},
  };
  for (const Case& c : cases) {
    const SettingSpec* spec = FindSetting(c.section, c.key);
    const std::string label = std::string(c.section) + "." + c.key + " = " + c.toml;
    if (!spec) {
      Check(false, "no spec for " + label);
      continue;
    }
    Value doc = ParseOrDie("v = " + std::string(c.toml));
    const Value* file_value = doc.Get({"v"});
    std::optional<PrefValue> got = file_value ? FileToPref(*spec, *file_value) : std::nullopt;
    Check(got.has_value() && *got == c.pref, "file to pref: " + label);
    std::optional<Value> back = PrefToFile(*spec, c.pref);
    Check(back.has_value() && file_value && Equivalent(*back, *file_value), "pref to file: " + label);
  }
}

void WrongValues() {
  g_section = "wrong values";
  struct Case { const char* section; const char* key; const char* toml; };
  const Case bad[] = {
      {"appearance", "mode", "\"Mono\""},       {"appearance", "mode", "\"dark\""},        {"appearance", "mode", "1"},
      {"appearance", "mode", "true"},           {"appearance", "mode", "\"\""},
      {"appearance", "page_frame", "1"},        {"appearance", "page_frame", "\"Rounded card\""}, {"appearance", "page_frame", "\"card\""},
      {"appearance", "favorite_columns", "2"},  {"appearance", "favorite_columns", "7"},   {"appearance", "favorite_columns", "\"4\""},
      {"appearance", "favorite_columns", "4.0"},{"appearance", "favorite_columns", "-4"},  {"appearance", "favorite_columns", "9223372036854775807"},
      {"appearance", "dim_unloaded", "\"true\""},{"appearance", "dim_unloaded", "1"},      {"appearance", "dim_unloaded", "\"yes\""},
      {"appearance", "tab_size", "\"huge\""},   {"appearance", "tab_size", "1"},           {"appearance", "tab_size", "[\"compact\"]"},
      {"appearance", "tab_size", "{ a = 1 }"},  {"appearance", "tab_size", "1979-05-27"},  {"appearance", "tab_size", "1.5"},
      {"appearance", "tab_spacing", "\"wide\""},
      {"sidebar", "side", "\"top\""},           {"sidebar", "side", "0"},
      {"sidebar", "edge_reveal", "\"off\""},    {"sidebar", "edge_reveal", "0"},
      {"peek", "shift_click", "\"true\""},     {"peek", "leaving_pins", "1"},
      {"peek", "size", "\"Standard\""},        {"peek", "size", "1"},              {"peek", "size", "\"huge\""},
      {"peek", "dim", "\"none\""},             {"peek", "dim", "3"},               {"peek", "dim", "\"Strong\""},
      {"little_crescent", "open_links", "\"on\""},
      {"little_crescent", "idle_minutes", "5"},  {"little_crescent", "idle_minutes", "\"10\""}, {"little_crescent", "idle_minutes", "-10"},
      {"little_crescent", "idle_minutes", "10.0"},
      {"little_crescent", "hotkey", "\"⌃⌥Space\""}, {"little_crescent", "hotkey", "1"}, {"little_crescent", "hotkey", "\"Off\""},
      {"little_crescent", "remember_site_space", "0"},
      {"search", "suggestions", "\"false\""},   {"search", "hide_ai_overviews", "1"}, {"search", "hide_ai_other_engines", "\"no\""},
      {"search", "safe_search", "\"strict\""},
      {"search", "private_engine", "5"},         {"search", "private_engine", "true"},  {"search", "private_engine", "\"two words\""},
      {"search", "private_engine", "\"tab\\there\""}, {"search", "private_engine", "[\"duckduckgo.com\"]"},
      {"content_blocking", "ads_and_trackers", "\"off\""}, {"content_blocking", "cookie_banners", "0"},
  };
  for (const Case& c : bad) {
    const SettingSpec* spec = FindSetting(c.section, c.key);
    Value doc = ParseOrDie("v = " + std::string(c.toml));
    const std::string label = std::string(c.section) + "." + c.key + " = " + c.toml;
    Check(spec && doc.Get({"v"}) && !FileToPref(*spec, *doc.Get({"v"})).has_value(), "refused: " + label);
  }
  // A pref value the file has no word for
  const SettingSpec* tab_size = FindSetting("appearance", "tab_size");
  Check(!PrefToFile(*tab_size, PrefValue::Integer(7)).has_value(), "no word for 7");
  Check(!PrefToFile(*tab_size, PrefValue::Bool(true)).has_value(), "no word for a bool");
  Check(!PrefToFile(*FindSetting("appearance", "mode"), PrefValue::String("Mono")).has_value(), "no word for Mono");
  Check(!PrefToFile(*FindSetting("appearance", "favorite_columns"), PrefValue::Integer(2)).has_value(), "no number 2");
  // Text: up to 64 bytes without spaces or control characters.
  const SettingSpec* engine = FindSetting("search", "private_engine");
  Value long_text = ParseOrDie("v = \"" + std::string(kMaxSettingsTextBytes, 'k') + "\"");
  Check(FileToPref(*engine, *long_text.Get({"v"})).has_value(), "a text of the longest length");
  Value too_long = ParseOrDie("v = \"" + std::string(kMaxSettingsTextBytes + 1, 'k') + "\"");
  Check(!FileToPref(*engine, *too_long.Get({"v"})).has_value(), "a text one byte too long");
  Check(!PrefToFile(*engine, PrefValue::Integer(1)).has_value(), "no text for a number");
  Check(!PrefToFile(*engine, PrefValue::String("a b")).has_value(), "no text with a space");
  Check(PrefToFile(*engine, PrefValue::String("")).has_value(), "the empty text is allowed");
  Check(!PrefToFile(*FindSetting("peek", "size"), PrefValue::Integer(3)).has_value(), "no peek size 3");
  Check(!PrefToFile(*FindSetting("little_crescent", "idle_minutes"), PrefValue::Integer(5)).has_value(), "no idle time of 5 minutes");
}

void Resolving() {
  g_section = "resolve";
  {  // everything, in two ways of writing tables
    SettingsResolved r = ResolveSettings(ParseOrDie(
        "[appearance]\nmode = \"mono\"\npage_frame = \"edge\"\nfavorite_columns = 5\ndim_unloaded = true\ntab_size = \"large\"\ntab_spacing = \"roomy\"\n"
        "[sidebar]\nside = \"right\"\nedge_reveal = false\n"));
    Check(r.warnings.empty(), "no warnings");
    Check(r.settings.size() == 8, "eight settings");
    auto expect = [&](const char* pref, const PrefValue& want) {
      const ResolvedSetting* got = Find(r, pref);
      Check(got && got->value == want, std::string("resolved ") + pref);
    };
    expect("crescent.appearance.mode", PrefValue::String("mono"));
    expect("crescent.appearance.page_frame", PrefValue::Integer(2));
    expect("crescent.appearance.favorite_columns", PrefValue::Integer(5));
    expect("crescent.appearance.dim_unloaded", PrefValue::Bool(true));
    expect("crescent.appearance.tab_scale", PrefValue::Integer(2));
    expect("crescent.appearance.tab_spacing", PrefValue::Integer(2));
    expect("crescent.appearance.sidebar_side", PrefValue::Integer(1));
    expect("crescent.sidebar_edge_reveal", PrefValue::Bool(false));
  }
  {  // the new groups, in a file written by hand
    SettingsResolved r = ResolveSettings(ParseOrDie(
        "[peek]\nshift_click = false\nsize = \"large\"\ndim = \"strong\"\n"
        "[little_crescent]\nidle_minutes = 60\nhotkey = \"control_option_command_space\"\n"
        "[search]\nsafe_search = true\nprivate_engine = \"duckduckgo.com\"\n"
        "[content_blocking]\nads_and_trackers = false\n"));
    Check(r.warnings.empty() && r.settings.size() == 8, "eight new settings, no warnings");
    auto expect = [&](const char* pref, const PrefValue& want) {
      const ResolvedSetting* got = Find(r, pref);
      Check(got && got->value == want, std::string("resolved ") + pref);
    };
    expect("crescent.peek.shift_click", PrefValue::Bool(false));
    expect("crescent.peek.size", PrefValue::Integer(2));
    expect("crescent.peek.dim", PrefValue::Integer(3));
    expect("crescent.quick_window_idle_minutes", PrefValue::Integer(60));
    expect("crescent.quick_window_hotkey", PrefValue::Integer(2));
    expect("crescent.search.safe_search", PrefValue::Bool(true));
    expect("crescent.search.private_engine", PrefValue::String("duckduckgo.com"));
    expect("crescent.content_blocking.ads_and_trackers", PrefValue::Bool(false));
    Check(!Find(r, "crescent.content_blocking.cookie_banners") && !Find(r, "crescent.peek.leaving_pins"), "a key the file does not name is not set");
    // The words in the warnings.
    r = ResolveSettings(ParseOrDie("[peek]\nsize = \"huge\"\n[little_crescent]\nidle_minutes = 5\n[search]\nprivate_engine = 3\n[content_blocking]\nads_and_trackers = \"off\"\n"));
    const std::vector<std::string> want = {
        "peek.size can't be \"huge\"; use compact, standard or large",
        "little_crescent.idle_minutes can't be 5; use 0, 10, 60 or 720",
        "search.private_engine can't be 3; use a search engine's keyword in quotes (\"\" for the default engine)",
        "content_blocking.ads_and_trackers can't be \"off\"; use true or false",
    };
    Check(r.settings.empty() && r.warnings == want, "wrong values in the new groups are warnings of their own");
  }
  {  // dotted keys at the top level are the same thing
    SettingsResolved r = ResolveSettings(ParseOrDie("appearance.tab_size = \"compact\"\nsidebar.side = \"left\"\n"));
    Check(r.warnings.empty() && r.settings.size() == 2, "dotted keys");
  }
  {  // nothing set
    SettingsResolved r = ResolveSettings(ParseOrDie(""));
    Check(r.settings.empty() && r.warnings.empty(), "an empty file sets nothing");
    r = ResolveSettings(ParseOrDie("[appearance]\n[sidebar]\n"));
    Check(r.settings.empty() && r.warnings.empty(), "empty sections set nothing");
  }
  {  // a bad value costs only its own key
    SettingsResolved r = ResolveSettings(ParseOrDie("[appearance]\nmode = \"mono\"\ntab_size = \"huge\"\ntab_spacing = \"roomy\"\n"));
    Check(r.settings.size() == 2 && Find(r, "crescent.appearance.mode") && Find(r, "crescent.appearance.tab_spacing") && !Find(r, "crescent.appearance.tab_scale"),
          "the good keys apply");
    Check(r.warnings.size() == 1, "one warning");
    if (!r.warnings.empty()) CheckEq(r.warnings[0], "appearance.tab_size can't be \"huge\"; use compact, default or large", "the warning's words");
  }
  {  // the warning for each kind of wrong value
    SettingsResolved r = ResolveSettings(ParseOrDie(
        "[appearance]\ndim_unloaded = \"yes\"\nfavorite_columns = 9\nmode = 3\npage_frame = [1]\ntab_size = { a = 1 }\ntab_spacing = 1979-05-27\n"
        "[sidebar]\nside = 1.5\nedge_reveal = \"a\\tb\"\n"));
    Check(r.settings.empty(), "nothing applies");
    const std::vector<std::string> want = {
        "appearance.dim_unloaded can't be \"yes\"; use true or false",
        "appearance.favorite_columns can't be 9; use 3, 4, 5 or 6",
        "appearance.mode can't be 3; use spectrum or mono",
        "appearance.page_frame can't be a list; use rounded, square or edge",
        "appearance.tab_size can't be a table; use compact, default or large",
        "appearance.tab_spacing can't be a date or time; use tight, default or roomy",
        "sidebar.side can't be 1.5; use left or right",
        "sidebar.edge_reveal can't be \"a?b\"; use true or false",
    };
    Check(r.warnings.size() == want.size(), "eight warnings, got " + std::to_string(r.warnings.size()));
    for (size_t i = 0; i < want.size() && i < r.warnings.size(); ++i) CheckEq(r.warnings[i], want[i], "warning " + std::to_string(i));
  }
  {  // unknown keys and sections, and a section that is not a table
    SettingsResolved r = ResolveSettings(ParseOrDie(
        "colour = 1\n[appearance]\ncolour = \"red\"\nmode = \"mono\"\n[nope]\nx = 1\n[sidebar]\nside = { a = 1 }\n"));
    Check(r.settings.size() == 1 && Find(r, "crescent.appearance.mode"), "the known key applies");
    const std::vector<std::string> want = {"colour isn't a Crescent setting", "appearance.colour isn't a Crescent setting", "nope isn't a Crescent setting",
                                           "sidebar.side can't be a table; use left or right"};
    Check(r.warnings == want, "unknown key warnings");
    r = ResolveSettings(ParseOrDie("appearance = 3\nsidebar = \"left\"\n"));
    Check(r.settings.empty() && r.warnings.size() == 2, "a section that is not a table");
    if (r.warnings.size() == 2) CheckEq(r.warnings[0], "appearance must be a [appearance] table of settings", "section warning");
  }
  {  // a long string is cut short, quotes and backslashes are escaped
    SettingsResolved r = ResolveSettings(ParseOrDie("[appearance]\ntab_size = \"" + std::string(100, 'x') + "\"\nmode = \"a\\\"b\\\\c\"\n"));
    Check(r.warnings.size() == 2, "two warnings");
    if (r.warnings.size() == 2) {
      CheckEq(r.warnings[0], "appearance.tab_size can't be \"" + std::string(40, 'x') + "...\"; use compact, default or large", "cut at 40");
      CheckEq(r.warnings[1], "appearance.mode can't be \"a\\\"b\\\\c\"; use spectrum or mono", "escapes");
    }
    // multi-byte text is never cut inside a character
    std::string e_acute;
    for (int i = 0; i < 60; ++i) e_acute += "\xc3\xa9";
    r = ResolveSettings(ParseOrDie("[appearance]\ntab_size = \"" + e_acute + "\"\n"));
    std::string want_text;
    for (int i = 0; i < 40; ++i) want_text += "\xc3\xa9";
    if (!r.warnings.empty()) CheckEq(r.warnings[0], "appearance.tab_size can't be \"" + want_text + "...\"; use compact, default or large", "cut on a character");
  }
  {  // a hostile file cannot make a long list
    std::string text = "[appearance]\n";
    for (int i = 0; i < 100; ++i) text += "k" + std::to_string(i) + " = 1\n";
    SettingsResolved r = ResolveSettings(ParseOrDie(text));
    Check(r.warnings.size() == kMaxSettingsWarnings, "the list is cut to the real warnings");
    Check(r.more_warnings == 100 - kMaxSettingsWarnings, "…and the ones left out are counted");
    for (const std::string& line : r.warnings) Check(line.find("more") == std::string::npos || line.find("isn't a Crescent setting") != std::string::npos, "every line is a real warning");
    // a long key name is shortened too
    r = ResolveSettings(ParseOrDie("[appearance]\n" + std::string(200, 'k') + " = 1\n"));
    Check(!r.warnings.empty() && r.warnings[0].size() < 100, "a long key is cut");
  }
  {  // not a table at all
    SettingsResolved r = ResolveSettings(Value::MakeString("x"));
    Check(r.settings.empty() && r.warnings.empty(), "a value that is not a table sets nothing");
  }
}

// The shipped default file is a documented file that sets nothing; every covered key is in it, as a comment.
void ShippedDefault(const std::string& path) {
  g_section = "shipped default";
  if (path.empty()) return;
  std::ifstream in(path, std::ios::binary);
  std::stringstream buffer;
  buffer << in.rdbuf();
  const std::string text = buffer.str();
  Check(!text.empty(), "the shipped default file is there: " + path);
  ParseResult parsed = Parse(text);
  Check(parsed.ok, "it parses");
  Check(parsed.ok && parsed.value.size() == 0, "it sets nothing");
  SettingsResolved r = ResolveSettings(parsed.value);
  Check(r.settings.empty() && r.warnings.empty(), "no settings, no warnings");
  for (const SettingSpec& spec : AllSettings()) {
    // `# key = value`, with the section's header above it as a comment line
    Check(text.find("# [" + std::string(spec.section) + "]") != std::string::npos, std::string("section documented: ") + spec.section);
    Check(text.find("# " + std::string(spec.key) + " = ") != std::string::npos, "key documented: " + SettingPath(spec));
    for (const char* word : spec.words) Check(text.find(word) != std::string::npos, std::string("word documented: ") + word);
  }
  // Un-commenting every documented line gives a file that parses and applies every key with today's default.
  std::string active;
  std::istringstream lines(text);
  std::string line;
  while (std::getline(lines, line)) {
    if (line.rfind("# [", 0) == 0) active += line.substr(2) + "\n";
    else if (line.size() > 2 && line.rfind("# ", 0) == 0 && line.find(" = ") != std::string::npos && line.find(" = ") < 24) active += line.substr(2) + "\n";
  }
  ParseResult all = Parse(active);
  Check(all.ok, "every documented line is valid TOML once un-commented");
  SettingsResolved everything = ResolveSettings(all.value);
  Check(everything.warnings.empty() && everything.settings.size() == AllSettings().size(), "and sets every covered key to an allowed value");
  // today's defaults
  auto is = [&](const char* pref, const PrefValue& want) {
    const ResolvedSetting* got = Find(everything, pref);
    Check(got && got->value == want, std::string("documented default of ") + pref);
  };
  is("crescent.appearance.mode", PrefValue::String("spectrum"));
  is("crescent.appearance.page_frame", PrefValue::Integer(0));
  is("crescent.appearance.favorite_columns", PrefValue::Integer(4));
  is("crescent.appearance.dim_unloaded", PrefValue::Bool(false));
  is("crescent.appearance.tab_scale", PrefValue::Integer(1));
  is("crescent.appearance.tab_spacing", PrefValue::Integer(1));
  is("crescent.appearance.sidebar_side", PrefValue::Integer(0));
  is("crescent.sidebar_edge_reveal", PrefValue::Bool(true));
  is("crescent.peek.shift_click", PrefValue::Bool(true));
  is("crescent.peek.leaving_pins", PrefValue::Bool(true));
  is("crescent.peek.size", PrefValue::Integer(1));
  is("crescent.peek.dim", PrefValue::Integer(2));
  is("crescent.quick_window", PrefValue::Bool(true));
  is("crescent.quick_window_idle_minutes", PrefValue::Integer(0));
  is("crescent.quick_window_hotkey", PrefValue::Integer(0));
  is("crescent.quick_window_remember_site", PrefValue::Bool(true));
  is("search.suggest_enabled", PrefValue::Bool(true));
  is("crescent.search.hide_ai_overviews", PrefValue::Bool(false));
  is("crescent.search.hide_ai_other_engines", PrefValue::Bool(false));
  is("crescent.search.safe_search", PrefValue::Bool(false));
  is("crescent.search.private_engine", PrefValue::String(""));
  is("crescent.content_blocking.ads_and_trackers", PrefValue::Bool(true));
  is("crescent.content_blocking.cookie_banners", PrefValue::Bool(true));
}

}  // namespace

int main(int argc, char** argv) {
  TheMapItself();
  WordsToPrefsAndBack();
  WrongValues();
  Resolving();
  ShippedDefault(argc > 1 ? argv[1] : "");
  std::printf("settings map: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
