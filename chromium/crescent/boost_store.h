// Copyright 2026 Crescent Authors. MIT License.
// The Boosts preference (boost_policy.h has the rules): a Profile preference holding a list of records
//   {"id", "name", "host", "enabled", "created_ms", "color": {"mode": "off"|"tint"|"invert", "hue", "saturation"}, "font", "font_scale_percent", "text_case": ""|"upper"|"lower",
//    "zapped": [selectors], "css", "js"}.
// It is read through the rules (a record that cannot be put right is left out; the rest are kept) and written only if every record passes them. It is never synced and
// never exported: the preference is registered without a sync flag, and nothing in crescent_export.h or the sync collectors reads it.
#pragma once

#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/values.h"
#include "components/prefs/pref_registry_simple.h"
#include "components/prefs/pref_service.h"
#include "crescent/boost_policy.h"

namespace crescent::boost {

inline void RegisterBoostPrefs(PrefRegistrySimple* registry) { registry->RegisterListPref(kBoostsPref); }

inline base::DictValue ToValue(const Boost& b) {
  base::DictValue record;
  record.Set("id", b.id);
  record.Set("name", b.name);
  record.Set("host", b.host);
  record.Set("enabled", b.enabled);
  // A double: a time in milliseconds does not fit a preference integer.
  record.Set("created_ms", static_cast<double>(b.created_ms));
  base::DictValue color;
  color.Set("mode", ModeName(b.color_mode));
  color.Set("hue", b.hue);
  color.Set("saturation", b.saturation);
  record.Set("color", std::move(color));
  record.Set("font", b.font);
  record.Set("font_scale_percent", b.font_scale_percent);
  record.Set("text_case", CaseName(b.text_case));
  base::ListValue zapped;
  for (const std::string& selector : b.zapped) zapped.Append(selector);
  record.Set("zapped", std::move(zapped));
  record.Set("css", b.css);
  record.Set("js", b.js);
  return record;
}

// One stored record, put right by Sanitize; nothing for what is not a record or has no usable id and host.
inline std::optional<Boost> FromValue(const base::Value& value) {
  const base::DictValue* record = value.GetIfDict();
  if (!record) return std::nullopt;
  Boost b;
  // A stored record is on only when it says so with a true: a missing or damaged flag never turns on a saved script (a new Boost is on by default, in NewBoost).
  b.enabled = false;
  const std::string* text = record->FindString("id");
  if (!text) return std::nullopt;
  b.id = *text;
  text = record->FindString("host");
  if (!text) return std::nullopt;
  b.host = *text;
  if ((text = record->FindString("name"))) b.name = *text;
  if (const std::optional<bool> enabled = record->FindBool("enabled")) b.enabled = *enabled;
  if (const std::optional<double> created = record->FindDouble("created_ms")) b.created_ms = *created >= 0 && *created < 9e15 ? static_cast<int64_t>(*created) : 0;
  if (const base::DictValue* color = record->FindDict("color")) {
    if ((text = color->FindString("mode"))) {
      if (!ParseMode(*text, &b.color_mode)) b.color_mode = ColorMode::kOff;
    }
    if (const std::optional<double> hue = color->FindDouble("hue")) b.hue = *hue;
    if (const std::optional<double> saturation = color->FindDouble("saturation")) b.saturation = *saturation;
  }
  if ((text = record->FindString("font"))) b.font = *text;
  if (const std::optional<int> scale = record->FindInt("font_scale_percent")) b.font_scale_percent = *scale;
  if ((text = record->FindString("text_case"))) {
    if (!ParseCase(*text, &b.text_case)) b.text_case = TextCase::kNone;
  }
  if (const base::ListValue* zapped = record->FindList("zapped")) {
    for (const base::Value& selector : *zapped)
      if (selector.is_string()) b.zapped.push_back(selector.GetString());
  }
  if ((text = record->FindString("css"))) b.css = *text;
  if ((text = record->FindString("js"))) b.js = *text;
  if (!Sanitize(&b)) return std::nullopt;
  return b;
}

// The Profile's Boosts: every record that could be read, the first of any id, at most kMaxBoosts.
inline std::vector<Boost> ReadBoosts(const PrefService* prefs) {
  std::vector<Boost> list;
  if (!prefs) return list;
  for (const base::Value& value : prefs->GetList(kBoostsPref)) {
    if (list.size() >= kMaxBoosts) break;
    std::optional<Boost> b = FromValue(value);
    if (!b || FindBoost(list, b->id)) continue;
    // Past the budget for all Boosts together a record keeps its place and its look but loses its code and zapped elements (the same rule as a write's).
    if (TotalPayloadBytes(list) + PayloadBytes(*b) > kMaxTotalPayloadBytes) {
      b->css.clear();
      b->js.clear();
      b->zapped.clear();
    }
    list.push_back(std::move(*b));
  }
  return list;
}

// Writes the list, but only a valid one: false, and nothing written, if any record breaks the rules, an id is there twice, the list is too long or the code and zapped elements of all of them together are over the budget.
inline bool WriteBoosts(PrefService* prefs, const std::vector<Boost>& list) {
  if (!prefs || list.size() > kMaxBoosts || !FitsBudget(list)) return false;
  base::ListValue values;
  std::vector<std::string> ids;
  for (const Boost& b : list) {
    if (!IsValid(b) || std::find(ids.begin(), ids.end(), b.id) != ids.end()) return false;
    ids.push_back(b.id);
    values.Append(ToValue(b));
  }
  prefs->SetList(kBoostsPref, std::move(values));
  return true;
}

}  // namespace crescent::boost
