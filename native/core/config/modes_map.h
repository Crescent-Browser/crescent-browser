// Copyright 2026 Crescent Authors. MIT License.
// modes/<id>.toml (v0.2 step 5, PR 5.8): a set of settings, rules and widgets that is laid over the person's own files while the mode is on. The portable half:
// which files are modes, reading one, refusing what a mode may not hold, and laying its rules and widgets over the resolved rules and layout. Turning a mode off is
// reading the base again, so nothing here changes what it is given. Design: docs/plans/v0.2/files-and-rules.md, (h) Modes.
//
//   title = "Focus"                          # optional; the file's name otherwise
//
//   [settings.sidebar]                       # a key of settings.toml whose value stays in the browser's memory (modes_map.cc kRefused)
//   side = "right"
//
//   [rule.x-quiet]                           # as in rules.toml; comes before every rule of rules.toml
//   site = "x.com"
//   keep_loaded = false
//
//   [rule.gh-prs]                            # an id rules.toml has: this one takes its place, or, with only disabled = true, switches it off
//   disabled = true
//
//   [widget.timer]                           # as in layout.toml, but only a mod's line (`source`) or `hidden = true`
//   slot = "sidebar.top"
//   source = "mod:alex.pomodoro/timer"
//
// A mode holds no code, no key, no command, no menu, no download rule and no approval. Whatever else is written is ignored with a warning.
//
// Pure, C++20, standard library only, no exceptions, no file I/O.
#pragma once

#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/layout_map.h"
#include "native/core/config/mode_ids.h"
#include "native/core/config/rules_map.h"
#include "native/core/config/settings_map.h"
#include "native/core/config/toml.h"

namespace crescent::config {

inline constexpr char kModesFolderName[] = "modes";
inline constexpr size_t kMaxModes = 32;
inline constexpr size_t kMaxModeFileBytes = 64 * 1024;
inline constexpr size_t kMaxModeWarnings = 20;
// "modes/focus.toml".
std::string ModeFileName(std::string_view id);

struct ModeFiles {
  std::vector<std::string> ids;       // sorted
  std::vector<std::string> warnings;  // at most kMaxModeWarnings
};
// Which of the names in modes/ are modes. A hidden file and a file that does not end in ".toml" (a README) say nothing.
ModeFiles SelectModeFiles(std::span<const std::string> names);

// One mode as its file reads.
struct Mode {
  std::string id;
  std::string title;                        // the id when the file writes none
  std::vector<ResolvedSetting> settings;    // the keys the mode sets, each with a good value
  std::vector<Rule> rules;                  // in their own order
  std::vector<std::string> disabled_rules;  // the ids of the rules of rules.toml that are off
  std::vector<WidgetEntry> widgets;         // mods' lines
  std::vector<std::string> hides;           // the ids of the widgets that are not drawn
  std::vector<std::string> warnings;        // at most kMaxModeWarnings
  size_t more_warnings = 0;
};

// Reads one mode's parsed file. Never fails: whatever is wrong is left out with a warning.
Mode ResolveMode(std::string_view id, const Value& file, const PatternNormalizer& normalizer = PatternNormalizer());

// Titles are what a person picks a mode by: one that reads like another mode's, a command's or "Off" gets its file name behind it, "Focus (deep.toml)".
void NameModesApart(std::vector<Mode>* modes);

// The rules while `mode` is on. A mode's rule with the id of a rule of `base` takes its place; a disabled one is gone; the mode's other rules come first.
RulesResolved OverlayModeRules(const RulesResolved& base, const Mode& mode);

struct OverlaidLayout {
  LayoutResolved layout;
  std::vector<std::string> warnings;  // the widgets of the mode that the limits leave out
};
// The layout while `mode` is on: a mode's widget takes the place of the one with its id, or is added; a hidden one is not drawn. The limits of layout.toml hold, and
// what is over them is the mode's, never the base's. Panels are not a mode's.
OverlaidLayout OverlayModeLayout(const LayoutResolved& base, const Mode& mode);

}  // namespace crescent::config
