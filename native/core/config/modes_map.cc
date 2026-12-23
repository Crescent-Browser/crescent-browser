// Copyright 2026 Crescent Authors. MIT License.
// modes/<id>.toml: see modes_map.h.
#include "native/core/config/modes_map.h"

#include <algorithm>
#include <utility>

#include "native/core/config/command_registry.h"
#include "native/core/config/commands_map.h"  // ReadTitleKey, ShownText, kMaxCommandTitleBytes

namespace crescent::config {

namespace {

constexpr char kDisabledKey[] = "disabled";

// A mode's settings live in the browser's memory only, so that off, a crash and a restart give everything back. A key whose value leaves it when it applies (a file, the
// system, another part's storage, the person's scripts) is not a mode's.
struct RefusedSetting {
  std::string_view section;
  std::string_view key;
  const char* why;
};
constexpr RefusedSetting kRefused[] = {
    {"appearance", "mode", "the colour mode is written into themed files, Chromium's preferences and the theme hooks"},
    {"content_blocking", "ads_and_trackers", "the content blocker stores it and keeps lasting rules"},
    {"content_blocking", "cookie_banners", "the content blocker stores it and keeps lasting rules"},
    {"little_crescent", "hotkey", "it takes a shortcut from the whole computer"},
};

void Cap(std::vector<std::string>* warnings, size_t* more) {
  if (warnings->size() <= kMaxModeWarnings) return;
  *more += warnings->size() - kMaxModeWarnings;
  warnings->resize(kMaxModeWarnings);
}

void ReadSettings(const Value& settings, Mode* mode) {
  if (!settings.IsTable()) {
    mode->warnings.push_back("settings must be tables, such as [settings.appearance]");
    return;
  }
  Value allowed = Value::MakeTable();
  for (size_t i = 0; i < settings.size(); ++i) {
    const std::string& section = settings.key(i);
    // Sync sends data away and the scripts' control channel is a grant: neither is for a file that only switches how the browser looks and behaves.
    if (section == "sync" || section == "scripts") {
      mode->warnings.push_back("settings." + section + ": a mode cannot set this; write it in settings.toml");
      continue;
    }
    const Value& table = settings.item(i);
    if (!table.IsTable()) {
      allowed.Set(section, table);
      continue;
    }
    Value kept = Value::MakeTable();
    for (size_t j = 0; j < table.size(); ++j) {
      const std::string& key = table.key(j);
      const auto refused = std::ranges::find_if(kRefused, [&](const RefusedSetting& each) { return each.section == section && each.key == key; });
      if (refused == std::end(kRefused)) {
        kept.Set(key, table.item(j));
      } else {
        mode->warnings.push_back("settings." + section + "." + key + ": a mode cannot set this, because " + refused->why + "; write it in settings.toml");
      }
    }
    allowed.Set(section, std::move(kept));
  }
  SettingsResolved resolved = ResolveSettings(allowed);
  mode->settings = std::move(resolved.settings);
  for (const std::string& warning : resolved.warnings) mode->warnings.push_back("settings." + warning);
  mode->more_warnings += resolved.more_warnings;
}

void ReadRules(const Value& rules, const PatternNormalizer& normalizer, Mode* mode) {
  if (!rules.IsTable()) {
    mode->warnings.push_back("rule must be tables, such as [rule.quiet]");
    return;
  }
  Value kept = Value::MakeTable();
  for (size_t i = 0; i < rules.size(); ++i) {
    const std::string& id = rules.key(i);
    Value table = rules.item(i);
    if (const Value* disabled = table.IsTable() ? table.Find(kDisabledKey) : nullptr) {
      const std::string where = "rule." + ShownText(id);
      if (!disabled->IsBool()) {
        mode->warnings.push_back(where + ": disabled must be true or false, without quotes");
        continue;
      }
      if (disabled->bool_value()) {
        if (table.size() != 1) {
          mode->warnings.push_back(where + ": a rule that is disabled holds nothing else; this one is ignored");
        } else if (!IsEntryId(id)) {
          mode->warnings.push_back(where + ": not a rule's id");
        } else {
          mode->disabled_rules.push_back(id);
        }
        continue;
      }
      table.Erase(kDisabledKey);
    }
    kept.Set(id, std::move(table));
  }
  Value file = Value::MakeTable();
  file.Set("rule", std::move(kept));
  RulesResolved resolved = ResolveRules(file, normalizer);
  mode->rules = std::move(resolved.rules);
  for (std::string& warning : resolved.warnings) mode->warnings.push_back(std::move(warning));
  mode->more_warnings += resolved.more_warnings;
}

void ReadWidgets(const Value& widgets, Mode* mode) {
  if (!widgets.IsTable()) {
    mode->warnings.push_back("widget must be tables, such as [widget.timer]");
    return;
  }
  Value kept = Value::MakeTable();
  for (size_t i = 0; i < widgets.size(); ++i) {
    const std::string& id = widgets.key(i);
    const Value& table = widgets.item(i);
    // A program is code, and a mode runs none: only a mod's line (the mod is on because the person turned it on) or a table that only hides.
    if (table.IsTable() && table.Find("source") == nullptr && !(table.size() == 1 && table.Find("hidden") != nullptr)) {
      mode->warnings.push_back("widget." + ShownText(id) + ": a mode's widget is a mod's line (source) or only hidden = true; a mode runs no program");
      continue;
    }
    kept.Set(id, table);
  }
  Value file = Value::MakeTable();
  file.Set("widget", std::move(kept));
  LayoutResolved resolved = ResolveLayout(file, {});
  mode->widgets = std::move(resolved.widgets);
  mode->hides = std::move(resolved.hides);
  for (std::string& warning : resolved.warnings) mode->warnings.push_back(std::move(warning));
  mode->more_warnings += resolved.more_warnings;
  for (WidgetEntry& widget : mode->widgets) widget.file = ModeFileName(mode->id);
}

}  // namespace

std::string ModeFileName(std::string_view id) { return std::string(kModesFolderName) + "/" + std::string(id) + ".toml"; }

ModeFiles SelectModeFiles(std::span<const std::string> names) {
  constexpr std::string_view kSuffix = ".toml";
  std::vector<std::string> sorted(names.begin(), names.end());
  std::sort(sorted.begin(), sorted.end());
  ModeFiles files;
  size_t over = 0;
  for (const std::string& name : sorted) {
    if (name.starts_with('.') || !name.ends_with(kSuffix)) continue;
    std::string id = name.substr(0, name.size() - kSuffix.size());
    if (!IsModeId(id)) {
      if (files.warnings.size() < kMaxModeWarnings) {
        files.warnings.push_back(ShownText(name) + ": a mode's name has a-z, 0-9 and - only, is at most 32 bytes and is not \"off\"");
      }
      continue;
    }
    if (files.ids.size() >= kMaxModes) {
      ++over;
      continue;
    }
    files.ids.push_back(std::move(id));
  }
  if (over > 0 && files.warnings.size() < kMaxModeWarnings) {
    files.warnings.push_back("at most " + std::to_string(kMaxModes) + " modes are read; " + std::to_string(over) + " more are ignored");
  }
  return files;
}

Mode ResolveMode(std::string_view id, const Value& file, const PatternNormalizer& normalizer) {
  Mode mode;
  mode.id = std::string(id);
  mode.title = mode.id;
  if (!file.IsTable()) return mode;
  for (size_t i = 0; i < file.size(); ++i) {
    const std::string& key = file.key(i);
    if (key == "title") {
      std::string title;
      bool present = false;
      std::string problem;
      if (!ReadTitleKey(file, "title", kMaxCommandTitleBytes, &title, &present, &problem)) {
        mode.warnings.push_back(std::move(problem));
      } else if (!title.empty()) {
        mode.title = std::move(title);
      }
    } else if (key == "settings") {
      ReadSettings(file.item(i), &mode);
    } else if (key == "rule") {
      ReadRules(file.item(i), normalizer, &mode);
    } else if (key == "widget") {
      ReadWidgets(file.item(i), &mode);
    } else {
      mode.warnings.push_back(ShownText(key) + ": a mode holds title, settings, rule and widget only");
    }
  }
  Cap(&mode.warnings, &mode.more_warnings);
  return mode;
}

void NameModesApart(std::vector<Mode>* modes) {
  const auto folded = [](std::string_view text) {
    std::string out(text);
    for (char& c : out) {
      if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
  };
  std::vector<std::string> titles;
  titles.reserve(modes->size());
  for (const Mode& mode : *modes) titles.push_back(folded(mode.title));
  for (size_t i = 0; i < modes->size(); ++i) {
    const bool taken = titles[i] == kModeOff || std::ranges::count(titles, titles[i]) > 1 ||
                       std::ranges::any_of(Commands(), [&](const CommandInfo& command) { return folded(command.description) == titles[i]; });
    Mode& mode = (*modes)[i];
    if (taken) mode.title += " (" + mode.id + ".toml)";
  }
}

RulesResolved OverlayModeRules(const RulesResolved& base, const Mode& mode) {
  const auto in_base = [&base](const std::string& id) { return std::ranges::find(base.rules, id, &Rule::id) != base.rules.end(); };
  RulesResolved result;
  result.warnings = base.warnings;
  result.more_warnings = base.more_warnings;
  for (const Rule& rule : mode.rules) {
    if (!in_base(rule.id)) result.rules.push_back(rule);
  }
  for (const Rule& rule : base.rules) {
    if (std::ranges::find(mode.disabled_rules, rule.id) != mode.disabled_rules.end()) continue;
    const auto replaced = std::ranges::find(mode.rules, rule.id, &Rule::id);
    result.rules.push_back(replaced == mode.rules.end() ? rule : *replaced);
  }
  return result;
}

OverlaidLayout OverlayModeLayout(const LayoutResolved& base, const Mode& mode) {
  OverlaidLayout result;
  result.layout = base;
  std::vector<WidgetEntry>& widgets = result.layout.widgets;
  const auto in_slot = [&widgets](WidgetSlot slot) { return static_cast<size_t>(std::ranges::count(widgets, slot, &WidgetEntry::slot)); };
  const auto left_out = [&result](const std::string& id, const std::string& why) { result.warnings.push_back("widget." + id + ": " + why + "; this one is ignored"); };
  for (const std::string& id : mode.hides) {
    for (WidgetEntry& widget : widgets) {
      if (widget.id == id) widget.hidden = true;
    }
  }
  for (const WidgetEntry& widget : mode.widgets) {
    const auto old = std::ranges::find(widgets, widget.id, &WidgetEntry::id);
    const bool moves = old == widgets.end() || old->slot != widget.slot;
    if (old == widgets.end() && widgets.size() >= kMaxWidgets) {
      left_out(widget.id, "at most " + std::to_string(kMaxWidgets) + " widgets are used");
      continue;
    }
    if (moves && in_slot(widget.slot) >= kMaxWidgetsPerSlot) {
      left_out(widget.id, std::string(WidgetSlotName(widget.slot)) + " takes at most " + std::to_string(kMaxWidgetsPerSlot) + " widgets");
      continue;
    }
    if (old == widgets.end()) {
      widgets.push_back(widget);
    } else {
      *old = widget;
    }
  }
  std::ranges::stable_sort(widgets, {}, &WidgetEntry::order);
  return result;
}

}  // namespace crescent::config
