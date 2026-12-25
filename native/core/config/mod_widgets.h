// Copyright 2026 Crescent Authors. MIT License.
// The lines of the sidebar's widget slot (v0.2 step 7, row 18; docs/plans/v0.2/themes-boosts-mods.md, B3 "Sidebar widget"): what a mod may put in a line
// (chrome.crescent.widgets.set), what the browser keeps of it, and the rows that layout.toml's `source = "mod:..."` widgets give. The views only draw these rows.
//
// WidgetSource is where a row comes from. ModWidgetSource holds the last content each mod set, keyed by the extension that set it, until the mod is forgotten (it is turned
// off, changed or removed). The lines of the person's own programs (`exec`) are ScriptWidgetSource's (script_widgets.h), and MergedWidgetSource is the two together.
//
// A line is data and never markup: a text of at most kMaxWidgetTextChars characters, a badge of at most kMaxWidgetBadgeChars, a tooltip of at most kMaxWidgetTooltipChars and a
// tone. The character rules are theme names': UTF-8 with no control character, line break, text-direction or invisible character. What breaks a rule is refused whole.
//
// Pure, C++20, standard library only, no exceptions, no file I/O.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/layout_map.h"
#include "native/core/config/mod_manifest.h"

namespace crescent::config {

inline constexpr size_t kMaxWidgetTextChars = 80;
inline constexpr size_t kMaxWidgetBadgeChars = 4;
inline constexpr size_t kMaxWidgetTooltipChars = 200;
// How often one mod may call widgets.set: a clock that ticks every second in all eight of its widgets stays inside it.
inline constexpr size_t kModWidgetSetsPerWindow = 120;
inline constexpr int64_t kModWidgetWindowMs = 10'000;
// Mods whose lines are kept at once (mods/ holds at most 64).
inline constexpr size_t kMaxModWidgetOwners = 128;
// Changes of the lines reach the sidebar at most this often.
inline constexpr int64_t kWidgetRedrawGapMs = 250;
inline constexpr size_t kMaxModWidgetIdBytes = 32;

// The most bytes a field of widgets.set may have ("text", "badge", "tooltip", "tone"), asked before it is copied or read; 0 for a key that is no field.
size_t ModWidgetFieldBytes(std::string_view key);
// A control character, line break, text-direction or invisible character, or bytes that are not UTF-8.
bool HasUnsafeWidgetCharacter(std::string_view text);

enum class WidgetTone { kNormal, kAccent, kWarn };
// "normal", "accent", "warn"; nothing else.
std::optional<WidgetTone> WidgetToneFromName(std::string_view name);

struct ModWidgetContent {
  ModWidgetContent();
  ModWidgetContent(const ModWidgetContent&);
  ModWidgetContent& operator=(const ModWidgetContent&);
  ~ModWidgetContent();
  std::string text, badge, tooltip;
  WidgetTone tone = WidgetTone::kNormal;
  bool operator==(const ModWidgetContent&) const = default;
};

// The text and badge lose the spaces at their ends. Empty when the content is taken, else why it is not ("text must be at most 80 characters").
std::string CheckModWidgetContent(ModWidgetContent* content);

// Who is calling: the extension that runs, the mod it is and the widgets its manifest declares.
struct ModWidgetOwner {
  ModWidgetOwner();
  ModWidgetOwner(const ModWidgetOwner&);
  ModWidgetOwner& operator=(const ModWidgetOwner&);
  ~ModWidgetOwner();
  std::string extension_id;
  std::string mod_id;
  std::string mod_name;  // the extension's name, which the row says it is from
  std::vector<ModWidgetEntry> declared;
};

// One line as the sidebar draws it.
struct WidgetRow {
  WidgetRow();
  WidgetRow(const WidgetRow&);
  WidgetRow& operator=(const WidgetRow&);
  ~WidgetRow();
  std::string layout_id;  // the table of layout.toml
  std::string extension_id;
  std::string mod_id;
  std::string widget_id;
  uint64_t generation = 0;  // one for each time the mod's lines were made: after a mod goes and comes back it is another
  std::string text, badge;
  WidgetTone tone = WidgetTone::kNormal;
  std::string tooltip;          // the accessible name, then the mod's tooltip
  std::string accessible_name;  // the title, the text, the badge and "from <mod name>"
  ModWidgetClick click = ModWidgetClick::kEvent;
  std::string open;  // the https address, for kOpen
  // A line of the person's own program (script_widgets.h). The fields of a mod above are then empty, and the ones below are not used for a mod's line.
  bool program = false;
  WidgetClass mark = WidgetClass::kNone;
  bool stale = false;  // the last run did not work: the text is an older one, or the widget's name when it never had one
  WidgetClick program_click = WidgetClick::kNone;
  std::string on_click;  // the address or the command's id
  bool operator==(const WidgetRow&) const = default;
  // The same row: the same place, mod and widget, and a click does the same. What it says may differ.
  bool SameAction(const WidgetRow& other) const;
};

class WidgetSource {
 public:
  virtual ~WidgetSource() = default;
  // The row of `widget`; nothing when this source has nothing to show for it (the widget is not this source's, its mod is not there, or it has not been filled).
  virtual std::optional<WidgetRow> RowFor(const WidgetEntry& widget) const = 0;
};

class ModWidgetSource : public WidgetSource {
 public:
  ModWidgetSource();
  ~ModWidgetSource() override;
  ModWidgetSource(const ModWidgetSource&) = delete;
  ModWidgetSource& operator=(const ModWidgetSource&) = delete;

  // widgets.set. Empty when taken, else "<CODE>: <sentence>" (BAD_ARGUMENTS, LIMIT). `changed` is set when a line reads differently now. `now_ms` is on a clock that
  // never goes back. A content with an empty text and an empty badge clears the line.
  std::string Set(const ModWidgetOwner& owner, std::string_view widget_id, ModWidgetContent content, int64_t now_ms, bool* changed);
  // Counts a call of `extension_id` against its rate: empty, or "LIMIT: <sentence>". Set counts its own; this is for a call that never reaches Set.
  std::string Count(const std::string& extension_id, int64_t now_ms);
  // The mod is gone (turned off, changed, removed): its lines go. True when there was one to show.
  bool Forget(std::string_view extension_id);
  std::optional<WidgetRow> RowFor(const WidgetEntry& widget) const override;
  // The lines of the mod `mod_id` that show, by widget id in order (what config-status.json lists).
  std::vector<std::pair<std::string, ModWidgetContent>> Lines(std::string_view mod_id) const;

 private:
  struct Owner {
    Owner();
    Owner(const Owner&);
    Owner& operator=(const Owner&);
    ~Owner();
    std::string mod_id;
    std::string mod_name;
    uint64_t generation = 0;
    std::vector<ModWidgetEntry> declared;
    std::map<std::string, ModWidgetContent, std::less<>> lines;
    std::vector<int64_t> calls;  // the counted calls of the window, the oldest first
  };
  std::map<std::string, Owner, std::less<>> owners_;  // by extension id
  uint64_t generations_ = 0;
};

// The rows of one slot, in layout.toml's order. A hidden widget, one with nothing to show and one of a source that is not here take no row.
std::vector<WidgetRow> BuildWidgetRows(const LayoutResolved& layout, WidgetSlot slot, const WidgetSource& source);

// The row that a press on `was` acts on now: the same action, still placed, shown and with content. Nothing when there is none.
std::optional<WidgetRow> CurrentRow(const LayoutResolved& layout, const WidgetSource& source, const WidgetRow& was);

// The rows of the mod `mod_id` that are placed and shown, in either slot, each widget once (what config-status.json lists).
std::vector<WidgetRow> PlacedWidgetRows(const LayoutResolved& layout, const WidgetSource& source, std::string_view mod_id);

// The command a click on a widget of on_click "panel" runs (the side panel slot's).
std::string ModPanelCommandId(std::string_view mod_id);

}  // namespace crescent::config
