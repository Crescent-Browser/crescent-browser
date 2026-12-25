// Copyright 2026 Crescent Authors. MIT License.
// layout.toml (v0.2 step 5, PR 5.7): the declaration of widget slots. The portable half: reading the `[widget.<id>]` tables, their limits and order, and reading what a
// widget's program prints. The line of a mod (`source`) is mod_widgets.h's, that of a program (`exec`) script_widgets.h's. Design: docs/plans/v0.2/files-and-rules.md, (i) Widget slots.
//
//   [widget.prs]
//   slot = "sidebar.top"                     # or "sidebar.bottom"
//   title = "Pull requests"                  # optional
//   exec = ["scripts/open-prs"]              # the program and its arguments: no shell, no placeholders in the arguments
//   interval = "5m"                          # 30s to 24h; default 5m
//   on_click = "https://github.com/pulls"    # optional: an http or https address, or a command's id
//   order = 10                               # optional, lower first
//   secrets = ["API_TOKEN"]                  # optional: the program gets CRESCENT_SECRET_API_TOKEN (secrets.h)
//
// A line that a mod fills has `source = "mod:<mod id>/<widget id>"` in place of `exec`, with no `interval`, no `secrets` and no `on_click` (the mod's manifest says those):
//
//   [widget.timer]
//   slot = "sidebar.top"
//   source = "mod:alex.pomodoro/timer"
//
// The id is the table's name ([a-z0-9][a-z0-9_-]{0,47}, entry_id.h). `slot` and one of `exec` or `source` are needed. `slot` is "sidebar.top" (above the tabs) or "sidebar.bottom" (above the
// footer). `title` is the accessibility name and the tooltip's first line, with the rules of a command's title. `exec` is read as a Live Folder's `run` is
// (ReadProgramList): argv[0] is scripts/<name>, ~/..., a place or a full path, and only a leading {path:name} is a placeholder; here no argument may hold a NUL.
// `on_click` is an http or https address with a host (IsPlainWebAddress, provider_rows.h, at most kMaxLiveItemUrlBytes, and no placeholder), or the id of a command of
// the registry or of an entry of commands.jsonc. `order` is a whole number (default 0,
// lower first), then the file's order. `hidden = true` keeps a widget from being drawn; it is what a mode writes (PR 5.8). A table that holds `hidden = true` and nothing
// else is no widget: it hides the widget of the same id, and so does such a table of local/layout.toml for a widget of the shared file.
//
// A table that is wrong in any way is ignored on its own, with one warning ("widget.prs: interval must be from 30s to 24h"; the status line and Settings put
// "layout.toml: " in front), and every other table still applies. The file as a whole never fails. Anything at the top of the file but `widget` and `panel` is refused:
// "layout.toml only declares widgets and panels". At most kMaxWidgets widgets, kMaxWidgetsPerSlot in a slot, counted in the file's order among the tables that read cleanly.
// local/layout.toml is laid over the shared file by id (OverlayEntries, "widget": a local table replaces the shared one with the same id as a whole). Each widget says
// which of the two files declared it (WidgetEntry::file).
//
// What the program of a widget prints (ReadWidgetOutput): the first 8 KiB of it. If, after trimming, it starts with "{", it is JSON with `text` (required, at
// most 200 bytes), `tooltip` (at most 1,000 bytes, on one line: a line break at an end is not trimmed away) and `class` (one word of [a-z0-9-]{1,32}; "ok",
// "warning", "critical" and "muted" are known and others are ignored). The JSON is RFC 8259 and nothing more, and a member written as null is refused like any other
// value of the wrong type. Otherwise the first line is the text, whatever the later lines hold. The character rules are those of command titles: UTF-8, no control
// character, line separator or bidirectional control. Only spaces that are UTF-8 as they stand are trimmed.
//
// It also holds where a mod's side panel sits (v0.2 step 7, PR 17; themes-boosts-mods.md, B3):
//
//   [panel.alex-pomodoro]
//   mod = "alex.pomodoro"       # needed: the mod whose panel this is
//   side = "right"              # "left" or "right" of the page; unset: where Chromium's side panel is
//   width = 420                 # of the panel's page, 360 to 1200; unset: Chromium's width. The window may make it narrower.
//   open_at_start = true        # opens when the browser starts, if the mod was already on then; default false
//
// The table's name follows the rules of a widget's id and says nothing else. Each mod has one such table: the first in the file's order, at most kMaxPanels in all.
// An unknown key, a wrong value or a missing `mod` ignores the table on its own. `key` is taken and not used (a note): bind mods.panel.<mod id> in keybindings.toml.
// Whether the mod is installed and on is not this file's business: an entry for one that is not does nothing, and the browser says so in config-status.json.
//
// Pure, C++20, standard library only, no exceptions, no file I/O.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/commands_map.h"
#include "native/core/config/entry_id.h"
#include "native/core/config/program_status.h"
#include "native/core/config/toml.h"

namespace crescent::config {

// The file this reads (loader.h's kKnownFiles has it too), and this computer's overlay of it (LocalFileName).
inline constexpr char kLayoutFileName[] = "layout.toml";
inline constexpr char kLocalLayoutFileName[] = "local/layout.toml";

inline constexpr size_t kMaxWidgets = 12;
inline constexpr size_t kMaxWidgetsPerSlot = 6;
inline constexpr size_t kMaxLayoutWarnings = 20;
inline constexpr size_t kMaxWidgetTitleBytes = kMaxCommandTitleBytes;
inline constexpr int64_t kMinWidgetIntervalSeconds = 30;
inline constexpr int64_t kMaxWidgetIntervalSeconds = 24 * 60 * 60;
inline constexpr int64_t kDefaultWidgetIntervalSeconds = 5 * 60;
inline constexpr char kWidgetEntryKeys[] = "slot, title, exec, source, interval, secrets, on_click, order and hidden";
inline constexpr char kLayoutOnlyWidgets[] = "layout.toml only declares widgets and panels";
inline constexpr size_t kMaxPanels = 12;
inline constexpr int64_t kMinPanelWidth = 360;  // Chromium's least width of a side panel's content
inline constexpr int64_t kMaxPanelWidth = 1200;
inline constexpr char kPanelEntryKeys[] = "mod, side, width, open_at_start and key";
// Why the program of a hidden widget does not run, as `programs` in config-status.json says it.
inline constexpr char kWidgetHiddenReason[] = "the widget is hidden";

enum class WidgetSlot { kSidebarTop, kSidebarBottom };
const char* WidgetSlotName(WidgetSlot slot);  // "sidebar.top", "sidebar.bottom"

// What a click on a widget does.
enum class WidgetClick {
  kNone,     // nothing
  kAddress,  // opens the page at `on_click`
  kCommand,  // runs the command or the entry of commands.jsonc whose id is `on_click`
};

// One `[widget.<id>]` table that reads cleanly.
struct WidgetEntry {
  std::string id;
  std::string file = kLayoutFileName;  // the file that declared it: kLayoutFileName or kLocalLayoutFileName
  WidgetSlot slot = WidgetSlot::kSidebarTop;
  std::string title;              // trimmed; empty when not written
  std::vector<std::string> argv;  // the program and its arguments, as written; empty for a mod's line
  std::string mod_id;             // source = "mod:<mod id>/<widget id>": the mod that fills the line, and which of its widgets; both empty for a program
  std::string mod_widget;
  int64_t interval_seconds = kDefaultWidgetIntervalSeconds;
  std::vector<std::string> secrets;  // the names the program is given (secrets.h)
  WidgetClick click = WidgetClick::kNone;
  std::string on_click;  // the address (trimmed) or the id; empty for kNone
  int64_t order = 0;
  bool hidden = false;
  bool local_only = false;  // the program is a full path: it works on this computer only
  bool inert = false;       // the program is {path:name} and this computer has no such place: the entry waits (it is not a mistake)
  std::string inert_code;   // kInertNoPath when inert, else empty
  std::string status;       // for an inert entry: "choose a folder for `finance` on this computer"
  bool operator==(const WidgetEntry&) const = default;
};

enum class PanelSide { kUnset, kLeft, kRight };

// One `[panel.<id>]` table that reads cleanly.
struct PanelEntry {
  std::string id;
  std::string file = kLayoutFileName;  // as WidgetEntry::file
  std::string mod;                     // IsModId
  PanelSide side = PanelSide::kUnset;
  int64_t width = 0;  // 0: unset
  bool open_at_start = false;
  bool operator==(const PanelEntry&) const = default;
};

struct LayoutResolved {
  std::vector<PanelEntry> panels;  // in the file's order, one for each mod
  const PanelEntry* FindPanelOfMod(std::string_view mod) const;
  std::vector<WidgetEntry> widgets;   // by `order`, then the file's order; both slots together; hidden ones included
  std::vector<std::string> hides;     // the ids of the tables that hold `hidden = true` and nothing else, in the file's order
  std::vector<std::string> warnings;  // one line per problem, in the order the file is read, at most kMaxLayoutWarnings
  size_t more_warnings = 0;           // how many more problems there were than are listed
  const WidgetEntry* Find(std::string_view id) const;
  bool operator==(const LayoutResolved&) const = default;
};

// Reads the merged layout.toml (the shipped default overlaid by the person's file; local/layout.toml already laid over it where the caller reads it). Never fails.
// `entry_ids` are the ids of the entries of commands.jsonc that a key runs, and `inert_entry_ids` those of the entries that read cleanly and that no key runs (a
// provider): CommandKeyIds. A widget whose `on_click` names a provider is kept, with no click and a warning. `context` is the one commands.jsonc reads its programs with:
// without it a {path:name} is inert with no warning, and with `check_places` it is a warning too.
LayoutResolved ResolveLayout(const Value& merged, std::span<const std::string> entry_ids, std::span<const std::string> inert_entry_ids = {},
                             const CommandContext* context = nullptr);

// What one file says about itself.
struct LayoutFileWarnings {
  std::vector<std::string> warnings;
  size_t more_warnings = 0;
};

// layout.toml and local/layout.toml read together. `resolved` is the effective layout, each widget with the file that declared it. A problem of the file or of one table judged on its own is said by the file that
// writes it (a shared table that the local file replaces still says its own: another computer reads it). The limits are judged on the effective layout and said by the
// file that holds the widget that is left out. `shared` and `local` are the merged values of the two files (the local one has no shipped default).
struct CombinedLayout {
  LayoutResolved resolved;
  LayoutFileWarnings shared;
  LayoutFileWarnings local;
};
CombinedLayout CombineLayoutFiles(const Value& shared, const Value& local, std::span<const std::string> entry_ids, std::span<const std::string> inert_entry_ids = {},
                                  const CommandContext* context = nullptr);

// A note for each panel of `resolved` that `file` declared and whose mod is not among `on_mods` (on with a panel): the entry does nothing.
std::vector<std::string> LayoutPanelNotes(const LayoutResolved& resolved, std::string_view file, std::span<const std::string> on_mods);

// The program widgets as `programs` in config-status.json lists them (program_status.h), in the layout's order, with why one does not run: it is hidden, it waits for a place
// of this computer, else `refusal` (ProgramStartRefusal: Run my programs is off, or programs do not run on this system). `resolved` holds the program's full path by widget id,
// where it is known, and `refusals` why the runner did not start it, the same way.
std::vector<ProgramEntry> LayoutProgramEntries(const LayoutResolved& layout, const std::string& refusal = std::string(),
                                               const std::map<std::string, std::string>& resolved = {}, const std::map<std::string, std::string>& refusals = {});

// ---- What a widget's program prints ----

inline constexpr size_t kMaxWidgetOutputBytes = 8 * 1024;
inline constexpr size_t kMaxWidgetTextBytes = 200;
inline constexpr size_t kMaxWidgetTooltipBytes = 1000;
inline constexpr size_t kMaxWidgetClassBytes = 32;

// The class a widget is drawn with. kNone: no `class`, or a word Crescent does not know.
enum class WidgetClass { kNone, kOk, kWarning, kCritical, kMuted };

struct WidgetOutput {
  bool ok = false;
  std::string text;     // trimmed, not empty, at most kMaxWidgetTextBytes
  std::string tooltip;  // trimmed, at most kMaxWidgetTooltipBytes; empty when there is none
  WidgetClass mark = WidgetClass::kNone;
  std::string problem;  // when !ok: "printed nothing", "printed a text longer than 200 bytes"
  bool operator==(const WidgetOutput&) const = default;
};

// Reads the standard output of a widget's program that ran to its end within its limits with exit code 0 (ScriptResult::ok()). Only the first kMaxWidgetOutputBytes
// are looked at. The JSON form is strict JSON (ParseOptions::json_strict), and keys other than `text`, `tooltip` and `class` are ignored.
WidgetOutput ReadWidgetOutput(std::string_view output);

}  // namespace crescent::config
