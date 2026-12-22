// Copyright 2026 Crescent Authors. MIT License.
// The settings map: see settings_map.h.
#include "native/core/config/settings_map.h"

#include <algorithm>
#include <iterator>

namespace crescent::config {

PrefValue PrefValue::Bool(bool v) {
  PrefValue out;
  out.kind = Kind::kBool;
  out.boolean = v;
  return out;
}
PrefValue PrefValue::Integer(int64_t v) {
  PrefValue out;
  out.kind = Kind::kInteger;
  out.integer = v;
  return out;
}
PrefValue PrefValue::String(std::string v) {
  PrefValue out;
  out.kind = Kind::kString;
  out.string = std::move(v);
  return out;
}

namespace {

// ---- The map. The words are what Settings shows today, lowercase and without spaces. The numbers are what the Profile's preference stores. ----

constexpr const char* kModeWords[] = {"spectrum", "mono"};
constexpr const char* kPageFrameWords[] = {"rounded", "square", "edge"};  // Rounded card, Square card, Edge to edge
constexpr int kPageFrameNumbers[] = {0, 1, 2};
constexpr const char* kTabSizeWords[] = {"compact", "default", "large"};
constexpr int kTabSizeNumbers[] = {0, 1, 2};
constexpr const char* kTabSpacingWords[] = {"tight", "default", "roomy"};
constexpr int kTabSpacingNumbers[] = {0, 1, 2};
constexpr const char* kSideWords[] = {"left", "right"};
constexpr int kSideNumbers[] = {0, 1};
// 5 and 6 were choices before the owner capped the row at four: a file that has them still reads, and the browser reads them as 4 (ParseFavoriteColumns).
constexpr int kFavoriteColumnNumbers[] = {3, 4, 5, 6};
constexpr const char* kPeekSizeWords[] = {"compact", "standard", "large"};  // Compact, Standard, Large
constexpr int kPeekSizeNumbers[] = {0, 1, 2};
constexpr const char* kPeekDimWords[] = {"off", "light", "standard", "strong"};  // Off, Light, Standard, Strong
constexpr int kPeekDimNumbers[] = {0, 1, 2, 3};
constexpr int kIdleMinuteNumbers[] = {0, 10, 60, 720};  // Never, After 10 minutes, After 1 hour, After 12 hours
constexpr const char* kHotkeyWords[] = {"off", "control_option_space", "control_option_command_space"};  // Off, ⌃⌥Space, ⌃⌥⌘Space
constexpr int kHotkeyNumbers[] = {0, 1, 2};

constexpr SettingSpec kSettings[] = {
    {"appearance", "mode", "crescent.appearance.mode", SettingKind::kChoiceString, kModeWords, {}},
    {"appearance", "page_frame", "crescent.appearance.page_frame", SettingKind::kChoiceInteger, kPageFrameWords, kPageFrameNumbers},
    {"appearance", "favorite_columns", "crescent.appearance.favorite_columns", SettingKind::kInteger, {}, kFavoriteColumnNumbers},
    {"appearance", "dim_unloaded", "crescent.appearance.dim_unloaded", SettingKind::kBool, {}, {}},
    {"appearance", "tab_size", "crescent.appearance.tab_scale", SettingKind::kChoiceInteger, kTabSizeWords, kTabSizeNumbers},
    {"appearance", "tab_spacing", "crescent.appearance.tab_spacing", SettingKind::kChoiceInteger, kTabSpacingWords, kTabSpacingNumbers},
    {"sidebar", "side", "crescent.appearance.sidebar_side", SettingKind::kChoiceInteger, kSideWords, kSideNumbers},
    {"sidebar", "edge_reveal", "crescent.sidebar_edge_reveal", SettingKind::kBool, {}, {}},
    // Peek (Settings > Links).
    {"peek", "shift_click", "crescent.peek.shift_click", SettingKind::kBool, {}, {}},
    {"peek", "leaving_pins", "crescent.peek.leaving_pins", SettingKind::kBool, {}, {}},
    {"peek", "new_tabs", "crescent.peek.new_tabs", SettingKind::kBool, {}, {}},
    {"peek", "size", "crescent.peek.size", SettingKind::kChoiceInteger, kPeekSizeWords, kPeekSizeNumbers},
    {"peek", "dim", "crescent.peek.dim", SettingKind::kChoiceInteger, kPeekDimWords, kPeekDimNumbers},
    // Little Crescent (Settings > Links).
    {"little_crescent", "open_links", "crescent.quick_window", SettingKind::kBool, {}, {}},
    {"little_crescent", "idle_minutes", "crescent.quick_window_idle_minutes", SettingKind::kInteger, {}, kIdleMinuteNumbers},
    {"little_crescent", "hotkey", "crescent.quick_window_hotkey", SettingKind::kChoiceInteger, kHotkeyWords, kHotkeyNumbers},
    {"little_crescent", "remember_site_space", "crescent.quick_window_remember_site", SettingKind::kBool, {}, {}},
    // Search options (Settings > Profile).
    {"search", "suggestions", "search.suggest_enabled", SettingKind::kBool, {}, {}},
    {"search", "hide_ai_overviews", "crescent.search.hide_ai_overviews", SettingKind::kBool, {}, {}},
    {"search", "hide_ai_other_engines", "crescent.search.hide_ai_other_engines", SettingKind::kBool, {}, {}},
    {"search", "safe_search", "crescent.search.safe_search", SettingKind::kBool, {}, {}},
    {"search", "private_engine", "crescent.search.private_engine", SettingKind::kText, {}, {}, SettingScope::kProfile,
     "a search engine's keyword in quotes (\"\" for the default engine)"},
    // Blocking ads, trackers and cookie banners (Settings > General): one setting for the whole browser, kept in Local State.
    {"content_blocking", "ads_and_trackers", "crescent.content_blocking.ads_and_trackers", SettingKind::kBool, {}, {}, SettingScope::kLocalState},
    {"content_blocking", "cookie_banners", "crescent.content_blocking.cookie_banners", SettingKind::kBool, {}, {}, SettingScope::kLocalState},
    // Theme sync (Settings > Account): a choice of this computer, off unless the person turns it on.
    {"sync", "themes", "crescent.sync.themes", SettingKind::kBool, {}, {}, SettingScope::kLocalState},
    // The control channel of the `crescent` tool (chromium/crescent/control_service.h): off unless this says true. Off by default until its live QA passes.
    {"scripts", "control", "crescent.control.enabled", SettingKind::kBool, {}, {}, SettingScope::kLocalState},
};

// "a, b or c"; "a or b"; "a".
std::string JoinWithOr(const std::vector<std::string>& items) {
  std::string out;
  for (size_t i = 0; i < items.size(); ++i) {
    if (i > 0) out += i + 1 == items.size() ? " or " : ", ";
    out += items[i];
  }
  return out;
}

// The length of the UTF-8 sequence that starts with `lead` (the parser only hands over valid text).
size_t SequenceLength(unsigned char lead) {
  if (lead < 0x80) return 1;
  if (lead >= 0xF0) return 4;
  if (lead >= 0xE0) return 3;
  return 2;
}

// A value as a person reads it in a warning: a string in quotes (cut short, control characters shown as ?), a number or word as written, a list or table by name.
std::string DescribeValue(const Value& value) {
  switch (value.type()) {
    case Type::kString: {
      constexpr size_t kMaxCharacters = 40;
      const std::string& text = value.string_value();
      std::string out = "\"";
      size_t characters = 0;
      for (size_t i = 0; i < text.size();) {
        if (characters == kMaxCharacters) {
          out += "...";
          break;
        }
        const unsigned char c = static_cast<unsigned char>(text[i]);
        const size_t length = std::min(SequenceLength(c), text.size() - i);
        if (c < 0x20 || c == 0x7F) {
          out += '?';
        } else if (c == '"') {
          out += "\\\"";
        } else if (c == '\\') {
          out += "\\\\";
        } else {
          out.append(text, i, length);
        }
        i += length;
        ++characters;
      }
      out += "\"";
      return out;
    }
    case Type::kInteger:
      return std::to_string(value.integer_value());
    case Type::kFloat: {
      std::string text;
      return Serialize(value, &text) ? text : "a number";
    }
    case Type::kBool:
      return value.bool_value() ? "true" : "false";
    case Type::kDateTime:
      return "a date or time";
    case Type::kArray:
      return "a list";
    case Type::kTable:
      return "a table";
  }
  return "that";
}

// A key as shown in a path: bare when it is plain, else in quotes, and never more than a short length.
std::string ShownKey(std::string_view key) {
  std::string out;
  size_t characters = 0;
  for (size_t i = 0; i < key.size();) {
    if (characters == 30) {
      out += "...";
      break;
    }
    const unsigned char c = static_cast<unsigned char>(key[i]);
    const size_t length = std::min(SequenceLength(c), key.size() - i);
    out += (c < 0x20 || c == 0x7F) ? std::string("?") : std::string(key.substr(i, length));
    i += length;
    ++characters;
  }
  return out;
}

}  // namespace

std::span<const SettingSpec> AllSettings() { return std::span<const SettingSpec>(kSettings); }

const SettingSpec* FindSetting(std::string_view section, std::string_view key) {
  for (const SettingSpec& spec : kSettings) {
    if (section == spec.section && key == spec.key) return &spec;
  }
  return nullptr;
}

const SettingSpec* FindSettingByPref(std::string_view pref) {
  for (const SettingSpec& spec : kSettings) {
    if (pref == spec.pref) return &spec;
  }
  return nullptr;
}

std::vector<const SettingSpec*> SettingsOfScope(SettingScope scope) {
  std::vector<const SettingSpec*> out;
  for (const SettingSpec& spec : kSettings) {
    if (spec.scope == scope) out.push_back(&spec);
  }
  return out;
}

std::string SettingPath(const SettingSpec& spec) { return std::string(spec.section) + "." + spec.key; }

std::string AllowedValues(const SettingSpec& spec) {
  std::vector<std::string> items;
  switch (spec.kind) {
    case SettingKind::kBool:
      return "true or false";
    case SettingKind::kChoiceInteger:
    case SettingKind::kChoiceString:
      for (const char* word : spec.words) items.push_back(word);
      break;
    case SettingKind::kInteger:
      for (int number : spec.numbers) items.push_back(std::to_string(number));
      break;
    case SettingKind::kText:
      return spec.text_hint;
  }
  return JoinWithOr(items);
}

// Text a person may write for a kText setting: short, no spaces, no control characters (the file's text is UTF-8 already).
static bool IsPlainText(const std::string& text) {
  if (text.size() > kMaxSettingsTextBytes) return false;
  for (const char c : text) {
    const unsigned char u = static_cast<unsigned char>(c);
    if (u <= 0x20 || u == 0x7F) return false;
  }
  return true;
}

std::optional<PrefValue> FileToPref(const SettingSpec& spec, const Value& file_value) {
  switch (spec.kind) {
    case SettingKind::kText:
      if (!file_value.IsString() || !IsPlainText(file_value.string_value())) return std::nullopt;
      return PrefValue::String(file_value.string_value());
    case SettingKind::kBool:
      if (!file_value.IsBool()) return std::nullopt;
      return PrefValue::Bool(file_value.bool_value());
    case SettingKind::kInteger:
      if (!file_value.IsInteger()) return std::nullopt;
      for (int number : spec.numbers) {
        if (file_value.integer_value() == number) return PrefValue::Integer(number);
      }
      return std::nullopt;
    case SettingKind::kChoiceInteger:
    case SettingKind::kChoiceString:
      if (!file_value.IsString()) return std::nullopt;
      for (size_t i = 0; i < spec.words.size(); ++i) {
        if (file_value.string_value() != spec.words[i]) continue;
        return spec.kind == SettingKind::kChoiceString ? PrefValue::String(spec.words[i]) : PrefValue::Integer(spec.numbers[i]);
      }
      return std::nullopt;
  }
  return std::nullopt;
}

std::optional<Value> PrefToFile(const SettingSpec& spec, const PrefValue& pref_value) {
  switch (spec.kind) {
    case SettingKind::kText:
      if (pref_value.kind != PrefValue::Kind::kString || !IsPlainText(pref_value.string)) return std::nullopt;
      return Value::MakeString(pref_value.string);
    case SettingKind::kBool:
      if (pref_value.kind != PrefValue::Kind::kBool) return std::nullopt;
      return Value::MakeBool(pref_value.boolean);
    case SettingKind::kInteger:
      if (pref_value.kind != PrefValue::Kind::kInteger) return std::nullopt;
      for (int number : spec.numbers) {
        if (pref_value.integer == number) return Value::MakeInteger(number);
      }
      return std::nullopt;
    case SettingKind::kChoiceInteger:
      if (pref_value.kind != PrefValue::Kind::kInteger) return std::nullopt;
      for (size_t i = 0; i < spec.words.size(); ++i) {
        if (pref_value.integer == spec.numbers[i]) return Value::MakeString(spec.words[i]);
      }
      return std::nullopt;
    case SettingKind::kChoiceString:
      if (pref_value.kind != PrefValue::Kind::kString) return std::nullopt;
      for (const char* word : spec.words) {
        if (pref_value.string == word) return Value::MakeString(word);
      }
      return std::nullopt;
  }
  return std::nullopt;
}

SettingsResolved ResolveSettings(const Value& merged) {
  SettingsResolved result;
  if (!merged.IsTable()) return result;
  std::vector<std::string> warnings;
  for (size_t i = 0; i < merged.size(); ++i) {
    const std::string& section_name = merged.key(i);
    const Value& section = merged.item(i);
    const std::string shown_section = ShownKey(section_name);
    bool known_section = false;
    for (const SettingSpec& spec : kSettings) known_section = known_section || section_name == spec.section;
    if (!known_section) {
      warnings.push_back(shown_section + " isn't a Crescent setting");
      continue;
    }
    if (!section.IsTable()) {
      warnings.push_back(shown_section + " must be a [" + shown_section + "] table of settings");
      continue;
    }
    for (size_t j = 0; j < section.size(); ++j) {
      const std::string& key = section.key(j);
      const Value& file_value = section.item(j);
      const SettingSpec* spec = FindSetting(section_name, key);
      if (!spec) {
        warnings.push_back(shown_section + "." + ShownKey(key) + " isn't a Crescent setting");
        continue;
      }
      std::optional<PrefValue> pref_value = FileToPref(*spec, file_value);
      if (!pref_value) {
        warnings.push_back(SettingPath(*spec) + " can't be " + DescribeValue(file_value) + "; use " + AllowedValues(*spec));
        continue;
      }
      result.settings.push_back({spec, std::move(*pref_value)});
    }
  }
  if (warnings.size() > kMaxSettingsWarnings) {
    result.more_warnings = warnings.size() - kMaxSettingsWarnings;
    warnings.resize(kMaxSettingsWarnings);
  }
  result.warnings = std::move(warnings);
  return result;
}

}  // namespace crescent::config
