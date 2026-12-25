// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/config/mod_widgets.h"

#include <algorithm>
#include <utility>

#include "native/core/config/commands_map.h"
#include "native/core/config/provider_rows.h"

namespace crescent::config {
namespace {

// Characters of text that is UTF-8.
size_t Characters(std::string_view text) {
  return static_cast<size_t>(std::count_if(text.begin(), text.end(), [](char c) { return (static_cast<unsigned char>(c) & 0xC0) != 0x80; }));
}

std::string CheckField(std::string_view name, std::string* value, size_t most, bool trim) {
  // The size first, so that nothing long is read.
  const std::string too_long = std::string(name) + " must be at most " + std::to_string(most) + " characters";
  if (value->size() > most * 4) return too_long;
  // Then the rules: trimming bytes that are not UTF-8 could leave something that passes.
  if (HasUnsafeWidgetCharacter(*value)) return std::string(name) + " has a control, text-direction or invisible character, or is not UTF-8";
  if (trim) *value = std::string(TrimTitleText(*value));
  if (Characters(*value) > most) return too_long;
  return std::string();
}

}  // namespace

size_t ModWidgetFieldBytes(std::string_view key) {
  if (key == "text") return kMaxWidgetTextChars * 4;
  if (key == "badge") return kMaxWidgetBadgeChars * 4;
  if (key == "tooltip") return kMaxWidgetTooltipChars * 4;
  if (key == "tone") return std::string_view("normal").size();
  return 0;
}

// A row's rule (HasForbiddenRowCharacter) and the two that theme names add: the soft hyphen and the tag characters.
bool HasUnsafeWidgetCharacter(std::string_view text) {
  return HasForbiddenRowCharacter(text) || text.find("\xC2\xAD") != std::string_view::npos || text.find("\xF3\xA0\x80") != std::string_view::npos ||
         text.find("\xF3\xA0\x81") != std::string_view::npos;
}

bool WidgetRow::SameAction(const WidgetRow& other) const {
  return layout_id == other.layout_id && extension_id == other.extension_id && mod_id == other.mod_id && widget_id == other.widget_id && generation == other.generation &&
         click == other.click && open == other.open && program == other.program && program_click == other.program_click && on_click == other.on_click;
}

ModWidgetContent::ModWidgetContent() = default;
ModWidgetContent::ModWidgetContent(const ModWidgetContent&) = default;
ModWidgetContent& ModWidgetContent::operator=(const ModWidgetContent&) = default;
ModWidgetContent::~ModWidgetContent() = default;
ModWidgetOwner::ModWidgetOwner() = default;
ModWidgetOwner::ModWidgetOwner(const ModWidgetOwner&) = default;
ModWidgetOwner& ModWidgetOwner::operator=(const ModWidgetOwner&) = default;
ModWidgetOwner::~ModWidgetOwner() = default;
WidgetRow::WidgetRow() = default;
WidgetRow::WidgetRow(const WidgetRow&) = default;
WidgetRow& WidgetRow::operator=(const WidgetRow&) = default;
WidgetRow::~WidgetRow() = default;
ModWidgetSource::Owner::Owner() = default;
ModWidgetSource::Owner::Owner(const Owner&) = default;
ModWidgetSource::Owner& ModWidgetSource::Owner::operator=(const Owner&) = default;
ModWidgetSource::Owner::~Owner() = default;
ModWidgetSource::ModWidgetSource() = default;
ModWidgetSource::~ModWidgetSource() = default;

std::optional<WidgetTone> WidgetToneFromName(std::string_view name) {
  if (name == "normal") return WidgetTone::kNormal;
  if (name == "accent") return WidgetTone::kAccent;
  if (name == "warn") return WidgetTone::kWarn;
  return std::nullopt;
}

std::string CheckModWidgetContent(ModWidgetContent* content) {
  std::string problem = CheckField("text", &content->text, kMaxWidgetTextChars, true);
  if (problem.empty()) problem = CheckField("badge", &content->badge, kMaxWidgetBadgeChars, true);
  if (problem.empty()) problem = CheckField("tooltip", &content->tooltip, kMaxWidgetTooltipChars, true);
  return problem;
}

std::string ModWidgetSource::Count(const std::string& extension_id, int64_t now_ms) {
  auto found = owners_.find(extension_id);
  if (found == owners_.end()) {
    if (owners_.size() >= kMaxModWidgetOwners) return "LIMIT: too many mods have a line in the sidebar";
    found = owners_.emplace(extension_id, Owner()).first;
    found->second.generation = ++generations_;
  }
  Owner& kept = found->second;
  std::erase_if(kept.calls, [now_ms](int64_t then) { return now_ms - then >= kModWidgetWindowMs; });
  if (kept.calls.size() >= kModWidgetSetsPerWindow) {
    return "LIMIT: a mod may set its widgets at most " + std::to_string(kModWidgetSetsPerWindow) + " times in " + std::to_string(kModWidgetWindowMs / 1000) + " seconds";
  }
  kept.calls.push_back(now_ms);
  return std::string();
}

std::string ModWidgetSource::Set(const ModWidgetOwner& owner, std::string_view widget_id, ModWidgetContent content, int64_t now_ms, bool* changed) {
  *changed = false;
  const char* const kUndeclared = "BAD_ARGUMENTS: your mod's manifest declares no widget with that id";
  if (owner.extension_id.empty()) return kUndeclared;
  // Every call counts, also one that is refused below.
  if (std::string limit = Count(owner.extension_id, now_ms); !limit.empty()) return limit;
  if (std::find_if(owner.declared.begin(), owner.declared.end(), [widget_id](const ModWidgetEntry& entry) { return entry.id == widget_id; }) == owner.declared.end()) return kUndeclared;
  if (std::string problem = CheckModWidgetContent(&content); !problem.empty()) return "BAD_ARGUMENTS: " + problem;
  Owner& kept = owners_.find(owner.extension_id)->second;
  kept.mod_id = owner.mod_id;
  kept.mod_name = owner.mod_name;
  kept.declared = owner.declared;
  const auto line = kept.lines.find(widget_id);
  // Nothing to show: no line.
  if (content.text.empty() && content.badge.empty()) {
    if (line != kept.lines.end()) {
      kept.lines.erase(line);
      *changed = true;
    }
    return std::string();
  }
  if (line == kept.lines.end()) {
    kept.lines.emplace(widget_id, std::move(content));
    *changed = true;
  } else if (line->second != content) {
    line->second = std::move(content);
    *changed = true;
  }
  return std::string();
}

bool ModWidgetSource::Forget(std::string_view extension_id) {
  const auto found = owners_.find(extension_id);
  if (found == owners_.end()) return false;
  const bool shown = !found->second.lines.empty();
  owners_.erase(found);
  return shown;
}

std::optional<WidgetRow> ModWidgetSource::RowFor(const WidgetEntry& widget) const {
  if (widget.mod_id.empty()) return std::nullopt;
  for (const auto& [extension_id, owner] : owners_) {
    if (owner.mod_id != widget.mod_id) continue;
    const auto line = owner.lines.find(widget.mod_widget);
    const auto declared = std::find_if(owner.declared.begin(), owner.declared.end(), [&widget](const ModWidgetEntry& entry) { return entry.id == widget.mod_widget; });
    if (line == owner.lines.end() || declared == owner.declared.end()) continue;
    const ModWidgetContent& content = line->second;
    WidgetRow row;
    row.layout_id = widget.id;
    row.extension_id = extension_id;
    row.mod_id = owner.mod_id;
    row.widget_id = widget.mod_widget;
    row.generation = owner.generation;
    row.text = content.text;
    row.badge = content.badge;
    row.tone = content.tone;
    const std::string& title = widget.title.empty() ? declared->title : widget.title;
    row.accessible_name = title;
    if (!content.text.empty()) row.accessible_name += ": " + content.text;
    if (!content.badge.empty()) row.accessible_name += ", " + content.badge;
    // Which mod it is, said first in the tooltip so that nothing the mod writes can push it away.
    const bool named = !owner.mod_name.empty() && owner.mod_name.size() <= kMaxModNameBytes && !HasUnsafeWidgetCharacter(owner.mod_name);
    row.accessible_name += ", from " + (named ? owner.mod_name : owner.mod_id);
    row.tooltip = content.tooltip.empty() ? row.accessible_name : row.accessible_name + "\n" + content.tooltip;
    row.click = declared->click;
    row.open = declared->open;
    return row;
  }
  return std::nullopt;
}

std::vector<std::pair<std::string, ModWidgetContent>> ModWidgetSource::Lines(std::string_view mod_id) const {
  for (const auto& [extension_id, owner] : owners_) {
    if (owner.mod_id == mod_id) return {owner.lines.begin(), owner.lines.end()};
  }
  return {};
}

std::vector<WidgetRow> BuildWidgetRows(const LayoutResolved& layout, WidgetSlot slot, const WidgetSource& source) {
  std::vector<WidgetRow> rows;
  // `widgets` is in layout.toml's order already (order, then the file's).
  for (const WidgetEntry& widget : layout.widgets) {
    if (widget.slot != slot || widget.hidden) continue;
    if (std::optional<WidgetRow> row = source.RowFor(widget)) rows.push_back(std::move(*row));
  }
  return rows;
}

std::optional<WidgetRow> CurrentRow(const LayoutResolved& layout, const WidgetSource& source, const WidgetRow& was) {
  for (const WidgetEntry& widget : layout.widgets) {
    if (widget.id != was.layout_id || widget.hidden) continue;
    if (std::optional<WidgetRow> row = source.RowFor(widget); row && row->SameAction(was)) return row;
  }
  return std::nullopt;
}

std::vector<WidgetRow> PlacedWidgetRows(const LayoutResolved& layout, const WidgetSource& source, std::string_view mod_id) {
  std::vector<WidgetRow> rows;
  for (WidgetSlot slot : {WidgetSlot::kSidebarTop, WidgetSlot::kSidebarBottom}) {
    for (WidgetRow& row : BuildWidgetRows(layout, slot, source)) {
      const bool listed = std::any_of(rows.begin(), rows.end(), [&row](const WidgetRow& other) { return other.widget_id == row.widget_id; });
      if (row.mod_id == mod_id && !listed) rows.push_back(std::move(row));
    }
  }
  return rows;
}

std::string ModPanelCommandId(std::string_view mod_id) { return "mods.panel." + std::string(mod_id); }

}  // namespace crescent::config
