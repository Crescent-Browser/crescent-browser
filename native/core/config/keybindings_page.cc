// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/config/keybindings_page.h"

#include <algorithm>
#include <cstdint>
#include <utility>

#include "native/core/config/commands_map.h"
#include "native/core/config/internal.h"

namespace crescent::config {
namespace {

// The Arabic letter mark turns the reading order as the marks ShownText knows do.
constexpr uint32_t kArabicLetterMark = 0x061C;

KeyLineMark MarkOf(const KeyLineNote& note) {
  if (note.warning) return KeyLineMark::kWarning;
  return note.changes_default ? KeyLineMark::kChanges : KeyLineMark::kNone;
}

std::string Spoken(const KeybindingsPageRow& row) {
  std::string out = "Line " + std::to_string(row.number) + ": ";
  if (row.mark == KeyLineMark::kWarning) out += "warning. ";
  if (row.mark == KeyLineMark::kChanges) out += "changes a default. ";
  out += std::ranges::all_of(row.text, [](char c) { return c == ' '; }) ? std::string("empty") : row.text;
  if (!row.note.empty()) out += "; " + row.note;
  return out;
}

std::string_view OlderVersion(bool older_in_use) {
  return older_in_use ? "the keys from the last version that could be read are still used" : "none of its keys are used";
}

}  // namespace

std::string ShowFileLine(std::string_view line, size_t max_bytes) {
  std::string out;
  size_t pos = 0;
  while (pos < line.size()) {
    if (out.size() >= max_bytes) {
      out += "…";
      break;
    }
    const internal::Decoded at = internal::DecodeAt(line, pos);
    const std::string_view written = line.substr(pos, at.length);
    pos += at.length;
    if (!at.valid) {
      out += "\xEF\xBF\xBD";
    } else if (at.code == kArabicLetterMark || HasControlCharacter(written)) {
      out += ' ';
    } else {
      out += written;
    }
  }
  return out;
}

ShownFile ShowFile(std::string_view text) {
  ShownFile file;
  // The byte order mark a Windows editor may put first is no part of the first line.
  if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);
  while (!text.empty()) {
    const size_t end = text.find('\n');
    std::string_view line = text.substr(0, end);
    text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
    if (file.lines.size() >= kMaxShownFileLines) {
      ++file.more;
      continue;
    }
    if (line.ends_with('\r')) line.remove_suffix(1);
    file.lines.push_back(ShowFileLine(line, kMaxShownLineBytes));
  }
  return file;
}

std::vector<KeyLineNote> ShownNotes(std::vector<KeyLineNote> notes, const ShownFile& file) {
  const size_t last = file.lines.size();
  for (KeyLineNote& note : notes) {
    if (note.kind == KeyLineKind::kError && file.more == 0 && last > 0) note.line = std::min(note.line, last);
    if (note.line <= last) note.note = ShowFileLine(note.note, kMaxShownNoteBytes);
  }
  std::erase_if(notes, [last](const KeyLineNote& note) { return note.line == 0 || note.line > last; });
  return notes;
}

KeybindingsPage BuildKeybindingsPage(const KeybindingsPageFacts& facts, const ShownFile& file, const std::vector<KeyLineNote>& notes, bool only_changes) {
  KeybindingsPage page;
  if (facts.safe_mode) {
    page.message = "Crescent is in safe mode, so it does not read keybindings.toml.";
    page.open_folder = true;
    return page;
  }
  if (!facts.has_folder) {
    page.message = "There is no config folder on this computer, so there is no keybindings.toml.";
    return page;
  }
  page.heading = ShowFileLine(facts.path, kMaxShownNoteBytes);
  if (!facts.loaded) {
    page.message = "Reading keybindings.toml…";
    return page;
  }
  switch (facts.state) {
    case FileState::kMissing:
      page.message = "No keybindings.toml yet. " + (facts.cannot_save.empty() ? std::string("A change in the Shortcuts tab creates it.") : facts.cannot_save);
      page.open_folder = true;
      return page;
    case FileState::kUnreadable:
      page.message = "keybindings.toml cannot be read; " + std::string(OlderVersion(facts.older_in_use)) + ".";
      page.show_file = true;
      return page;
    case FileState::kTooLarge:
      page.message = "keybindings.toml is larger than 1 MiB, so it is not read; " + std::string(OlderVersion(facts.older_in_use)) + ".";
      page.open_file = page.show_file = true;
      return page;
    case FileState::kError:
      page.message = "line " + std::to_string(facts.error.line) + ", column " + std::to_string(facts.error.column) + ": " +
                     ShowFileLine(facts.error.message, kMaxShownNoteBytes) + "; " + std::string(OlderVersion(facts.older_in_use));
      break;
    case FileState::kOk:
    case FileState::kSymlink:
      break;
  }
  if (!facts.read_at.empty()) page.heading += " · read " + facts.read_at;
  page.open_file = page.show_file = page.filter = true;

  size_t next = 0;  // the first note that is not before the line; they are in the order of the lines
  for (size_t i = 0; i < file.lines.size(); ++i) {
    KeybindingsPageRow row;
    row.number = i + 1;
    while (next < notes.size() && notes[next].line < row.number) ++next;
    if (next < notes.size() && notes[next].line == row.number) {
      row.note = notes[next].note;
      row.mark = MarkOf(notes[next]);
    }
    if (only_changes && row.mark == KeyLineMark::kNone) continue;
    row.text = file.lines[i];
    row.spoken = Spoken(row);
    page.rows.push_back(std::move(row));
  }
  if (file.more > 0) {
    page.more = "… " + std::to_string(file.more) + (file.more == 1 ? " more line. Open the file to see it." : " more lines. Open the file to see them.");
  }
  if (page.rows.empty() && page.message.empty()) {
    page.message = file.lines.empty() ? "keybindings.toml is empty." : "No line here changes a default key.";
  }
  return page;
}

size_t RowForLine(const std::vector<KeybindingsPageRow>& rows, size_t line) {
  if (rows.empty()) return 0;
  const auto at = std::ranges::lower_bound(rows, line, {}, &KeybindingsPageRow::number);
  return std::min(static_cast<size_t>(at - rows.begin()), rows.size() - 1);
}

}  // namespace crescent::config
