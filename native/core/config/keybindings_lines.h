// Copyright 2026 Crescent Authors. MIT License.
// What each line of keybindings.toml does on this system, in a few words: "was Downloads", "adds a key for Find in Page", "line 31 in [macos] wins", or the
// reader's warning. Settings > Shortcuts > Keybindings file shows these beside the text (keybindings_page.h).
//
// The notes come from the reading that binds the keys (ReadKeybindings), so they cannot say one thing while the keys do another. A line that says nothing about a key
// (a comment, a [section] header, an empty line) has no note, and a value written over several lines has its note at its first line.
//
// Pure, C++20, standard library only, no exceptions, no file I/O.
#pragma once

#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/keybindings_map.h"
#include "native/core/config/loader.h"

namespace crescent::config {

enum class KeyLineKind {
  kSame,         // what the key does by default anyway
  kOtherSystem,  // in a section of another system
  kOverridden,   // this system's section, or a choice saved by Settings, wins
  kNotActedOn,   // read, but of a kind this version does not run (none, today)
  kAdds,         // a key, sequence, held modifier or swipe that did nothing by default
  kOmits,        // omit_defaults
  kPreset,       // preset
  kTurnsOff,     // ""
  kReplaces,     // the key did something else by default
  kSkipped,      // not used: the note is the reader's warning
  kError,        // the file cannot be read as TOML, and this is where it stops
};

struct KeyLineNote {
  size_t line = 0;  // from 1
  KeyLineKind kind = KeyLineKind::kSame;
  std::string note;
  bool changes_default = false;  // a key that did something by default (the preset and omit_defaults counted in) does something else, or nothing
  bool warning = false;          // the reader warns about this line; a line that is used can have one too
  bool operator==(const KeyLineNote&) const = default;
};

// How many things are said of one line (keys written side by side in { }); the others are counted: "and 7 more".
inline constexpr size_t kMaxNotesOnOneLine = 3;

// One note for each line with something to say, in the order of the lines. `entry_ids` and `inert_entry_ids` as in ResolveKeybindings. `settings` are the choices Settings
// saved before it wrote the file: a line one of them beats says so. A text that is not TOML has one note, at the line of the error.
// The notes quote the file: show them through ShownText's rules, as the page does.
std::vector<KeyLineNote> DescribeKeybindingLines(std::string_view text, Os os, std::span<const std::string> entry_ids,
                                                 std::span<const std::string> inert_entry_ids = {}, std::span<const SettingsKey> settings = {});

}  // namespace crescent::config
