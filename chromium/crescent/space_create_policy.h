// Copyright 2026 Crescent Authors. MIT License.
// The "Create a Space" state (space_theme_editor.cc), as Arc has it: while the
// panel is open the window shows a blank temporary page and no Space icon of the
// bottom row is selected; the Space being made is a draft that the row does not
// list. Leaving the panel by any other way than Create Space (Cancel, a click on
// an existing Space's icon, a switch by key) removes the draft. Pure; tested in
// sidebar_policy_smoke (SPACE_CREATE_PASS).
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "base/values.h"

#include "crescent/start_page_urls.h"
#include "crescent/workspace_registry.h"

namespace crescent {

// Whether a Space shows in the bottom row, the Next/Previous Space order, Go to Space N and the Spaces page: a draft
// does not, so no icon stands for it and none is selected while the panel is open.
inline constexpr bool SpaceListedInRow(bool draft) { return !draft; }

// The Spaces a Profile's registry value lists in the row, in registry order: its non-draft Spaces, WHETHER OR NOT the registry can be written (a valid registry that is managed or read-only still has its
// Spaces, and the row, Go to Space N and the footer's icons must agree on them). Nothing for a missing or invalid value.
inline std::vector<std::string> RowSpaceIds(const base::Value* effective) {
  std::vector<std::string> ids;
  if (!effective || !effective->is_dict() || !IsValidWorkspaceRegistry(effective->GetDict())) return ids;
  const auto* spaces = effective->GetDict().FindList("spaces");  // `{}` is valid and has none
  if (!spaces) return ids;
  for (const auto& value : *spaces) {
    if (!SpaceListedInRow(IsDraftSpaceRecord(value.GetDict()))) continue;
    if (const auto* id = value.GetDict().FindString("id")) ids.push_back(*id);
  }
  return ids;
}

// The Space count every row shares for a Profile that is not loaded, after its Preferences file was read. `held`: the count now (written when the Profile was loaded, newer than a file that may not have
// been written yet); `last_file`: what the same file said when it was read before (none the first time); `file`: what it says now (none when it could not be read). The first reading only fills what is
// not known; a later reading that differs from the one before it is a change made on disk, and any such count (N to 0 too) replaces the held one.
inline std::optional<size_t> SharedSpaceCountAfterRead(std::optional<size_t> held, std::optional<size_t> last_file, std::optional<size_t> file) {
  if (!file) return held;
  if (!held || (last_file && *last_file != *file)) return file;
  return held;
}

// What the footer row knows of a Profile's Spaces: `known` when its registry was read (a loaded Profile's, or the saved file's of one that is not loaded),
// and then how many Spaces that are not drafts it has.
struct ProfileRowFacts {
  bool known = false;
  size_t real_spaces = 0;
  bool spaces_removed = false;  // the Profile's last Space was deleted on purpose (kProfileSpacesRemovedPref; it is cleared when a Space is made again)
};

// Whether a Profile has an icon in the bottom row at all (owner decision 2026-12-14, as Arc): a Profile with no Space of its own (its last Space was deleted:
// Settings lists it "Not used", or it has nothing yet but a draft) has NO icon, not a placeholder one. Only a Space makes it show again, the one the person makes
// for it (Create a Space, Settings > Profiles). A Profile whose registry could not be read keeps its one icon: it may well have Spaces.
// The empty dictionary `{}` is a VALID registry (a Profile with no Space: IsValidWorkspaceRegistry), so it is "known, none", not an unreadable one; only data that is damaged (a wrong type, an
// unknown version) is unknown. A Profile whose last Space was deleted on purpose has no icon even when its registry cannot be read now.
inline constexpr bool ProfileHasRowIcon(const ProfileRowFacts& facts) {
  if (facts.spaces_removed && facts.real_spaces == 0) return false;
  return !facts.known || facts.real_spaces > 0;
}

// The first real Space in registry order that is not `deleting`: MainSpaceExcept, which never picks a draft.
inline std::string MainRealSpaceExcept(const base::DictValue& registry, std::string_view deleting) { return MainSpaceExcept(registry, deleting); }

// Where a window is sent when it asks for `wanted`: that Space when it exists and is not a draft, otherwise the first real Space; empty when there is none.
// (The panel's own window shows its own draft by its own switch, not by this.)
inline std::string RealDestination(const base::DictValue& registry, std::string_view wanted) {
  if (!wanted.empty() && HasSpaceID(registry, wanted) && !IsDraftSpaceId(registry, wanted)) return std::string(wanted);
  return MainRealSpaceExcept(registry, std::string_view());
}

// The drafts of a Profile that no Create a Space panel of any of its windows holds (`open_panels`: the Spaces those panels are making): the person cannot finish
// them, so they go. Drafts are made together with their panel, so a draft without one means that the panel went away some way that left it behind.
inline std::vector<std::string> OrphanDraftSpaces(const base::DictValue& registry, const std::set<std::string>& open_panels) {
  std::vector<std::string> orphans;
  if (registry.empty() || !IsValidWorkspaceRegistry(registry)) return orphans;
  for (const auto& value : *registry.FindList("spaces")) {
    const auto& record = value.GetDict();
    if (record.FindBool(kSpaceDraftKey).value_or(false) && !open_panels.contains(*record.FindString("id"))) orphans.push_back(*record.FindString("id"));
  }
  return orphans;
}

// The Spaces a Space may be exported into a Folder of, in registry order: every real Space but itself (never a draft: nobody has created it, and exporting the Space
// away would leave the Profile with only a draft). Checked again when the export commits (ExportSpaceIntoFolder refuses a draft target).
inline std::vector<std::string> ExportDestinations(const base::DictValue& registry, std::string_view source) {
  std::vector<std::string> out;
  if (registry.empty() || !IsValidWorkspaceRegistry(registry)) return out;
  for (const auto& value : *registry.FindList("spaces")) {
    const auto& record = value.GetDict();
    if (*record.FindString("id") != source && !IsDraftSpaceRecord(record)) out.push_back(*record.FindString("id"));
  }
  return out;
}

// Where the pages of the Space being deleted are kept: `wanted` (the Space the person or the caller chose) when it is a real Space other than the deleted one,
// otherwise the first real Space. Never a draft, whoever supplied the id.
inline std::string DeleteDestination(const base::DictValue& registry, std::string_view deleting, std::string_view wanted) {
  if (!wanted.empty() && wanted != deleting && HasRealSpaceID(registry, wanted)) return std::string(wanted);
  return MainSpaceExcept(registry, deleting);
}

// Recovery for a draft that is the Profile's ONLY record and that no panel holds (an export or a removal that left it so, an older version's leftover): it cannot be
// removed (a Profile keeps a Space) and nothing can finish it, so it becomes a real Space: the draft flag goes, and the placeholder name "New Space" becomes "Home".
// True when the registry changed.
inline bool PromoteSoleOrphanDraft(base::DictValue& registry, const std::set<std::string>& open_panels) {
  if (registry.empty() || !IsValidWorkspaceRegistry(registry)) return false;
  auto* spaces = registry.FindList("spaces");
  if (spaces->size() != 1) return false;
  auto& record = spaces->front().GetDict();
  if (!IsDraftSpaceRecord(record) || open_panels.contains(*record.FindString("id"))) return false;
  record.Remove(kSpaceDraftKey);
  if (*record.FindString("name") == "New Space") record.Set("name", "Home");
  return IsValidWorkspaceRegistry(registry);
}

// Whether the open panel (making `draft`) must leave now, given the Space the window shows: the window left the draft
// for another Space (an icon, a key, the Library, a sync). `finishing`: Create Space or Cancel is already under way.
inline constexpr bool CreatePanelLeaves(std::string_view draft, std::string_view active, bool finishing) {
  return !finishing && draft != active;
}

// How a panel leaves: Cancel goes back to the Space it was opened from; any other way leaves the window where it now is
// (the click that left it chose that place) and only removes the draft.
enum class CreatePanelExit { kBackToPrevious, kStayWhereChosen };
inline constexpr CreatePanelExit CreatePanelExitFor(bool cancelled_by_button) {
  return cancelled_by_button ? CreatePanelExit::kBackToPrevious : CreatePanelExit::kStayWhereChosen;
}

// Create Space acts only on a name the registry would keep (not empty or only white space, not control characters): the same rule
// RenameSpace applies, so the button never makes a Space the registry would then call "New Space". Return in the name field
// follows the button.
inline bool CreateSpaceEnabled(std::u16string_view name) { return NormalizeSpaceName(name).has_value(); }

// The fill of the Create Space button (0xAARRGGBB, opaque): the draft Space's theme accent, as Arc's button takes its colour from
// the theme being made. A theme whose accent has almost no hue (the monochrome looks) would leave a grey button that reads as
// disabled, so it falls back to Crescent's own accent (`fallback`).
inline constexpr uint32_t kCreateFillLeastChroma = 40;
inline constexpr uint32_t CreateButtonFill(uint32_t draft_accent, uint32_t fallback) {
  const uint32_t r = (draft_accent >> 16) & 0xFF, g = (draft_accent >> 8) & 0xFF, b = draft_accent & 0xFF;
  const uint32_t high = std::max({r, g, b}), low = std::min({r, g, b});
  return ((draft_accent >> 24) == 0 || high - low < kCreateFillLeastChroma) ? (fallback | 0xFF000000u)
                                                                           : (draft_accent | 0xFF000000u);
}

// Escape with the panel open. The name field and the panel's own controls leave on it, and so does the blank page the window shows
// meanwhile (Crescent's own, the empty page: an input in it is not a site's). A text field that is not the panel's (the address)
// and a real web page keep their own Escape: a site's input, a video's full screen, a game. Not while a menu is open (its own
// Escape closes it) and not on a key held down.
// Whether a page is the one Crescent shows while the panel is open: its own start page (chrome://crescent-start/, with or without ?blank). Only that page is not a site's. An about:blank page, an empty address and a
// new tab page of another kind (Chromium's chrome://newtab, a site's own) keep their own Escape.
inline constexpr bool CreateModeBlankPage(std::string_view scheme, std::string_view host) { return scheme == "chrome" && host == kStartPageHost; }
enum class EscapeFocus {
  kPanel,           // the name field or a button of the panel
  kOtherTextField,  // the address field or another native text field
  kBlankPage,       // the page is Crescent's own empty page (chrome://crescent-start/, CreateModeBlankPage) and has the focus
  kOtherPage,       // a web page of a site has the focus
  kElsewhere,       // nothing that takes Escape itself (the sidebar, the window)
};
inline constexpr bool EscapeLeavesCreatePanel(EscapeFocus focus, bool menu_open, bool repeat) {
  if (menu_open || repeat) return false;
  return focus != EscapeFocus::kOtherTextField && focus != EscapeFocus::kOtherPage;
}

// The QA switch (`--crescent-panel-hit-qa=<file>`): while the panel is open, one line per mouse press in the window is appended to
// the file: the press's point, the window's non-client hit test there (HTCLIENT is 1, HTCAPTION 2), the view that takes the
// press and whether a button of the panel ran its own handler. It records and changes nothing.
// The top of a popover `height` high that would start at `top`, kept inside the window `window_top`..`window_bottom` (screen coordinates): moved up as far as it must, never above the window's top (one taller than the window starts at its top). The
// Choose a Theme editor opened level with its row and hung 400 points below a 900-high window.
inline constexpr int ClampPopoverTop(int top, int height, int window_top, int window_bottom) {
  const int highest = window_bottom - height;
  const int kept = top > highest ? highest : top;
  return kept < window_top ? window_top : kept;
}
// The same across: the left edge of a popover `width` wide that would start at `left`, kept inside `window_left`..`window_right` (a Mac's sidebar on the right, or a narrow window, would otherwise cut it off).
inline constexpr int ClampPopoverLeft(int left, int width, int window_left, int window_right) { return ClampPopoverTop(left, width, window_left, window_right); }
inline constexpr char kPanelHitQaSwitch[] = "crescent-panel-hit-qa";

}  // namespace crescent
