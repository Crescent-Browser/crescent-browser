// Copyright 2026 Crescent Authors. MIT License.
// The settings map (issue #279, PRs 3 and 4): which key of settings.toml is which browser preference, what type it is and which values are allowed, written in words.
// Converting a value from the file to the preference's value and back is pure, so every operating system tests it with plain ctest. The browser half
// (chromium/crescent/file_settings.*) feeds the results into a layer above every Profile's own preferences.
//
// A value in the file is a word (`tab_size = "compact"`), a bool or a small whole number, never the number the browser stores. An unknown key, or a value of
// the wrong type or word, is ignored for that key only and reported as a warning; every other key still applies.
//
// C++20, standard library only, no exceptions, no file I/O.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/toml.h"

namespace crescent::config {

// The file the map reads (loader.h's kKnownFiles has it too).
inline constexpr const char kSettingsFileName[] = "settings.toml";

// How many warnings are kept for one file, so that a hostile file cannot make a long list. The ones left out are counted (SettingsResolved::more_warnings).
inline constexpr size_t kMaxSettingsWarnings = 20;

// A browser preference's value: the three kinds the covered preferences use.
struct PrefValue {
  enum class Kind { kBool, kInteger, kString };
  Kind kind = Kind::kBool;
  bool boolean = false;
  int64_t integer = 0;
  std::string string;
  bool operator==(const PrefValue&) const = default;
  static PrefValue Bool(bool v);
  static PrefValue Integer(int64_t v);
  static PrefValue String(std::string v);
};

enum class SettingKind {
  kBool,          // true or false
  kChoiceInteger, // one of a few words; the preference stores the number that sits at the same place in `numbers`
  kChoiceString,  // one of a few words; the preference stores the word itself
  kInteger,       // a whole number from the list in `numbers`
  kText,          // a short piece of text without spaces or control characters (up to kMaxSettingsTextBytes); the empty text is allowed
};

// Where the browser keeps the preference. A Profile's preferences are one set per Profile (the file's key then applies to every Profile); Local State is the one
// set of the whole browser on this computer (the file's key is then the browser's one value).
enum class SettingScope { kProfile, kLocalState };

// The longest text a kText setting takes.
inline constexpr size_t kMaxSettingsTextBytes = 64;

struct SettingSpec {
  const char* section;  // the [table] in settings.toml
  const char* key;      // the key inside it
  const char* pref;     // the browser preference this key is
  SettingKind kind;
  std::span<const char* const> words;  // kChoiceInteger, kChoiceString: the allowed words, lowercase, no spaces
  std::span<const int> numbers;        // kChoiceInteger: the stored number of each word; kInteger: the allowed numbers
  SettingScope scope = SettingScope::kProfile;
  const char* text_hint = "";          // kText: what to write, as a person reads it in a warning ("a search engine's keyword in quotes")
};

// All covered settings, in the order the Settings window shows them.
std::span<const SettingSpec> AllSettings();
const SettingSpec* FindSetting(std::string_view section, std::string_view key);
const SettingSpec* FindSettingByPref(std::string_view pref);

// "appearance.tab_size": the key as a person writes and reads it.
std::string SettingPath(const SettingSpec& spec);
// The words or values that are allowed, as a person reads them: "compact, default or large", "true or false", "3, 4, 5 or 6".
std::string AllowedValues(const SettingSpec& spec);
// The settings of one scope, in the order of AllSettings().
std::vector<const SettingSpec*> SettingsOfScope(SettingScope scope);

// A file value as the preference's value. None when the file's value is not an allowed one (wrong type, a word that is not in the list, a number out of range).
std::optional<PrefValue> FileToPref(const SettingSpec& spec, const Value& file_value);
// A preference's value as the file value to write (a word, a bool or a number). None when the preference holds something the file has no word for.
std::optional<Value> PrefToFile(const SettingSpec& spec, const PrefValue& pref_value);

struct ResolvedSetting {
  const SettingSpec* spec = nullptr;
  PrefValue value;
};

struct SettingsResolved {
  std::vector<ResolvedSetting> settings;  // every key that is set, with a good value (in the file's order)
  std::vector<std::string> warnings;      // one line per problem, at most kMaxSettingsWarnings
  size_t more_warnings = 0;               // how many more problems there were than are listed
};

// Reads the merged settings.toml (the shipped default overlaid by the user's file). Never fails: whatever is wrong becomes a warning, and the rest still applies.
// Warnings read: `appearance.tab_size can't be "huge"; use compact, default or large` and `appearance.colour isn't a Crescent setting`.
SettingsResolved ResolveSettings(const Value& merged);

}  // namespace crescent::config
