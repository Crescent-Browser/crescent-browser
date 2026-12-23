// Copyright 2026 Crescent Authors. MIT License.
// What Settings > Shortcuts > Keybindings file shows: the text of keybindings.toml, a note beside each line that says something (keybindings_lines.h), and what is said
// when there is no text. The browser draws what these say and decides nothing of its own.
//
// The text is the person's, so it is made safe to draw first: at most kMaxShownFileLines lines, each cut at kMaxShownLineBytes, with bytes that are not UTF-8 as U+FFFD and
// the characters ShownText (commands_map.h) takes out, controls and the marks that turn the reading order round, as spaces.
//
// Pure, C++20, standard library only, no exceptions, no file I/O.
#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/keybindings_lines.h"
#include "native/core/config/loader.h"

namespace crescent::config {

inline constexpr size_t kMaxShownFileLines = 2000;
inline constexpr size_t kMaxShownLineBytes = 400;
inline constexpr size_t kMaxShownNoteBytes = 600;

// The start of a file, ready to draw.
struct ShownFile {
  std::vector<std::string> lines;
  size_t more = 0;  // the lines after them
  bool operator==(const ShownFile&) const = default;
};
ShownFile ShowFile(std::string_view text);
// One line of it, or a note about one.
std::string ShowFileLine(std::string_view line, size_t max_bytes);
// The notes of the lines ShowFile keeps, ready to draw. The note of an error on the empty line after the last one goes to the last.
std::vector<KeyLineNote> ShownNotes(std::vector<KeyLineNote> notes, const ShownFile& file);

struct KeybindingsPageFacts {
  bool loaded = false;         // the file has been looked at
  bool safe_mode = false;      // the config folder is not read
  bool has_folder = false;     // there is a config folder to look in
  std::string path;            // the file, as it is shown
  std::string read_at;         // when it was read, as it is shown: "14:02"; may be empty
  std::string cannot_save;     // why the Shortcuts tab cannot write the file, as a sentence; empty: it can
  FileState state = FileState::kMissing;
  Error error;                 // of kError
  bool older_in_use = false;   // the keys of an earlier version of the file are in use, since this one cannot be read
};

enum class KeyLineMark { kNone, kChanges, kWarning };

struct KeybindingsPageRow {
  size_t number = 0;  // of the line, from 1
  std::string text;
  std::string note;
  KeyLineMark mark = KeyLineMark::kNone;
  std::string spoken;  // the whole row as a screen reader says it
  bool operator==(const KeybindingsPageRow&) const = default;
};

struct KeybindingsPage {
  std::string heading;  // "~/.config/crescent/keybindings.toml · read 14:02"
  std::string message;  // what is said above the text, or in its place; may be empty
  std::vector<KeybindingsPageRow> rows;
  std::string more;     // under the last row: "… 340 more lines. Open the file to see them."
  bool filter = false;  // "Only changes" is of use
  bool open_file = false;
  bool show_file = false;
  bool open_folder = false;
  bool operator==(const KeybindingsPage&) const = default;
};
KeybindingsPage BuildKeybindingsPage(const KeybindingsPageFacts& facts, const ShownFile& file, const std::vector<KeyLineNote>& notes, bool only_changes);

// Which of `rows` stands where line `line` stood: that line, else the next one there is, else the last. 0 for no rows.
size_t RowForLine(const std::vector<KeybindingsPageRow>& rows, size_t line);

}  // namespace crescent::config
