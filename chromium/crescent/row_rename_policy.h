// Copyright 2026 Crescent Authors. MIT License.
// Renaming a tab in its sidebar row (crescent/row_rename.h): a double click on the row turns its title into a text field, with the
// name selected; Return or a click elsewhere saves, Escape cancels, an empty field gives the page's own title back. Pure rules, checked
// by sidebar_policy_smoke (ROW_RENAME_PASS).
#pragma once

#include <string>
#include <string_view>

namespace crescent {

// The longest name (SetPinName takes 256 UTF-16 units, and so does a folder's: NormalizeSpaceName).
inline constexpr size_t kMaxRowName = 256;

// What a new folder is called until it has a name of its own: it is made with it, its field shows it in grey, and left empty it stays.
inline constexpr char16_t kNewFolderName[] = u"New Folder";

// A mouse press on a row, as the rows see it.
struct RowPress {
  bool left_only = false;       // the left button alone
  int click_count = 1;          // 2 for the second click of a double click
  bool modifier = false;        // Shift, Cmd or Ctrl, Option held (selecting several rows)
  bool vertical = true;         // the sidebar, not tabs on top
  bool favorite = false;        // a tile of the Favorites grid: it has no title
  bool in_split = false;        // a page of a split view: its name is not its own to change here
};

// Whether the second click of a double click renames. The first click only selected the tab, as it always did.
inline bool PressStartsRename(const RowPress& press) {
  return press.left_only && press.click_count == 2 && !press.modifier && press.vertical && !press.favorite && !press.in_split;
}

// Whether the release that follows still counts: the pointer let go on the row and was not dragged away.
inline bool ReleaseStartsRename(bool started_by_press, bool inside_row, bool dragged) {
  return started_by_press && inside_row && !dragged;
}

inline bool IsLeadSurrogate(char16_t c) { return (c & 0xFC00) == 0xD800; }

// What the field's text means as a name: control characters become spaces, the ends are trimmed, and a name too long is cut (not in the
// middle of a character).
inline std::u16string CleanRowName(std::u16string_view typed) {
  std::u16string name(typed);
  for (char16_t& c : name)
    if (c < 0x20 || c == 0x7f) c = u' ';
  const size_t first = name.find_first_not_of(u' ');
  if (first == std::u16string::npos) return std::u16string();
  name = name.substr(first, name.find_last_not_of(u' ') - first + 1);
  if (name.size() > kMaxRowName) {
    size_t cut = kMaxRowName;
    if (IsLeadSurrogate(name[cut - 1])) --cut;
    name.resize(cut);
    const size_t last = name.find_last_not_of(u' ');
    name.resize(last == std::u16string::npos ? 0 : last + 1);
  }
  return name;
}

// What saving the field does: nothing when the text is what it began with (a page with no name of its own keeps taking its title from the
// page), else the cleaned text, which may be empty (the page's own title again). `initial`: the text the field began with; `current`: the
// name the tab has now (empty for none).
struct RowRenameResult {
  bool change = false;
  std::u16string name;
};
inline RowRenameResult RowRenameFor(std::u16string_view typed, std::u16string_view initial, std::u16string_view current) {
  RowRenameResult result;
  result.name = CleanRowName(typed);
  result.change = result.name != CleanRowName(initial) && result.name != current;
  return result;
}

// What the row writes before the field: its title's own start (a pin's emoji, the mark of a pin that has moved away), which is not part of
// the name. `shown` is the row's text, `name` the name it shows; the part of `shown` before `name`, or none when `name` does not end it.
inline std::u16string RowTitlePrefix(std::u16string_view shown, std::u16string_view name) {
  if (name.empty() || shown.size() < name.size() || shown.substr(shown.size() - name.size()) != name) return std::u16string();
  return std::u16string(shown.substr(0, shown.size() - name.size()));
}

}  // namespace crescent
