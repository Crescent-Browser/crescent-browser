// Copyright 2026 Crescent Authors. MIT License.
// Deleting a Space (space_menu.cc): a Space with no pins goes at once; one with pins asks, and the person chooses to
// move its tabs and folders to another Space of the same Profile or to archive them (the default; owner decision
// 2026-12-06, extended 2026-12-12 with the move). Pure; tested in sidebar_policy_smoke (SPACE_DELETE_PASS).
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace crescent {

// What a Space holds that a deletion would take away besides its Today tabs.
struct SpaceHoldings {
  size_t pinned_tabs = 0;      // pinned tabs of the Space in any window of the Profile, in folders or not
  size_t folders_with_pins = 0;  // its folders that hold a pin (pins no window holds included)
  size_t tabless_pins = 0;     // pins no tab holds (a closed window's, an imported page never opened)
  size_t unjoined_splits = 0;  // imported split views of the Space not one native split view yet, their panes open (SplitRecordHeld)
};

inline constexpr bool SpaceHasPins(const SpaceHoldings& holdings) {
  return holdings.pinned_tabs > 0 || holdings.folders_with_pins > 0 || holdings.tabless_pins > 0 || holdings.unjoined_splits > 0;
}

// What a Space or folder that has to be empty (the Hub has it in the Trash with its own mark) is looked at for, gathered straight from the browser by the host (phone_sync_apply.cc: ContainerHoldsAnything).
struct ContainerFacts {
  struct Folder { std::string id, space, parent; };       // every folder of the Profile ("" parent: at the top of its Space)
  struct Pin { std::string space, folder; };               // a pin that is not a Favorite: one the Profile keeps, or a pinned tab of any window of the Profile, whatever state it is in
  struct Page { std::string space; };                      // a page of Today in any window of the Profile that is not the Space's own empty page
  struct Imported { std::string space, parent; };          // an imported page not opened yet (not removed, not made a pin)
  std::vector<Folder> folders;
  std::vector<Pin> pins;
  std::vector<Page> pages;
  std::vector<Imported> imported;
  bool unreadable = false;  // a list that is there and cannot be read: nothing can be said, so it is not empty
};
// Whether the Space (`container_is_space`) or folder `container` holds anything, at any depth. In doubt it does.
inline bool ContainerHoldsAnything(const ContainerFacts& facts, const std::string& container, bool container_is_space) {
  if (facts.unreadable) return true;
  // Whether the folder `at` is `container` or is inside it (a Space's folders carry the Space's id).
  const auto in_container = [&](std::string at) {
    for (size_t depth = 0; !at.empty() && depth <= 64; ++depth) {
      if (!container_is_space && at == container) return true;
      const auto record = std::find_if(facts.folders.begin(), facts.folders.end(), [&](const ContainerFacts::Folder& folder) { return folder.id == at; });
      if (record == facts.folders.end()) return false;
      if (container_is_space && record->space == container) return true;
      at = record->parent;
    }
    return false;
  };
  for (const ContainerFacts::Folder& folder : facts.folders)
    if (folder.id != container && in_container(folder.id)) return true;
  for (const ContainerFacts::Pin& pin : facts.pins)
    if ((container_is_space && pin.space == container) || (!pin.folder.empty() && in_container(pin.folder))) return true;
  if (container_is_space)
    for (const ContainerFacts::Page& page : facts.pages)
      if (page.space == container) return true;
  for (const ContainerFacts::Imported& page : facts.imported)
    if ((container_is_space && page.space == container) || (!page.parent.empty() && in_container(page.parent))) return true;
  return false;
}

// A Profile's other Spaces are not the only ones that count: the last Space of a Profile may go while another Profile on this computer has one (owner decision 2026-12-13, as Arc). A draft being made is not one of the Profile's Spaces.
inline constexpr bool CanDeleteSpace(size_t spaces_not_draft) { return spaces_not_draft >= 2; }

// What Delete Space does for a Space, from how many real (not draft) Spaces its Profile has and how many Spaces the other Profiles have (an
// other Profile that is not loaded counts as one: it is opened to take the window, and gives itself a first Space when it has none).
//   kNormal         another Space of the same Profile stays: the pages go to its Archive, or move to a Space of the Profile.
//   kLastOfProfile  the Profile's only Space, another Profile has one: the ordinary Delete Space (the pages close into the Archive of this Profile, which no Space is left to show, so Library > Archived Tabs lists them
//                   under "From <Profile>"), after the window is handed to a Space of another Profile; the Profile is kept with no Spaces (Settings lists it as "Not used"). Only the Archive is offered: Move is for Spaces of the same Profile.
//   kOnlySpaceOfAll the very last Space of every Profile on this computer: it stays.
//   kNotASpace      a draft being made (the Create a Space panel): nothing to delete here.
//   kDraftOpen      the Profile's only real Space, with a Space being made in another window of the Profile: the registry would keep the draft, so the Profile could not be left with none. Finish or cancel it first.
enum class DeleteKind { kNormal, kLastOfProfile, kOnlySpaceOfAll, kNotASpace, kDraftOpen };
inline constexpr DeleteKind DeleteKindOf(size_t spaces_not_draft, size_t spaces_in_other_profiles, size_t drafts = 0) {
  if (spaces_not_draft >= 2) return DeleteKind::kNormal;
  if (spaces_not_draft == 0) return DeleteKind::kNotASpace;
  if (spaces_in_other_profiles == 0) return DeleteKind::kOnlySpaceOfAll;
  return drafts > 0 ? DeleteKind::kDraftOpen : DeleteKind::kLastOfProfile;
}
inline constexpr bool DeleteKindAllows(DeleteKind kind) { return kind == DeleteKind::kNormal || kind == DeleteKind::kLastOfProfile; }

// Why Delete Space is greyed out, as the short grey line under it in the Space menu (empty when it is not greyed out). `editable`: the Profile's Spaces can be changed here; `archive`: this window can use the Archive.
inline constexpr char16_t kDeleteWhyOnlySpace[] = u"Your only Space";
inline constexpr char16_t kDeleteWhyDraft[] = u"Still being made";
inline constexpr char16_t kDeleteWhyDraftOpen[] = u"Finish the new Space first";
inline constexpr char16_t kDeleteWhyLocked[] = u"Spaces can't be changed here";
inline constexpr char16_t kDeleteWhyNoArchive[] = u"The Archive isn't available";
inline std::u16string DeleteDisabledReason(DeleteKind kind, bool editable, bool archive) {
  if (!editable) return kDeleteWhyLocked;
  switch (kind) {
    case DeleteKind::kOnlySpaceOfAll: return kDeleteWhyOnlySpace;
    case DeleteKind::kNotASpace: return kDeleteWhyDraft;
    case DeleteKind::kDraftOpen: return kDeleteWhyDraftOpen;
    default: break;
  }
  return archive ? std::u16string() : std::u16string(kDeleteWhyNoArchive);
}

// The Space the window goes to when the Profile's last Space is deleted, from the other Profiles' places in the footer row (in the row's order): the first Profile whose row shows a Space of its own (its first Space).
// Only a Space the row shows counts, and the row shows a loaded Profile's real Spaces (never a draft): a Profile that is not loaded, and a Profile with no Space (one whose last Space was deleted: "Not used"), is not a place the
// pages can be kept in, since opening one would give it a Home that the deleted Space's pages were never checked against. `spaces` is how many Spaces the Profile shows in the row.
struct OtherProfileSpaces {
  std::string profile;
  std::string first_space;  // empty when the row has no icon of the Profile's own Spaces (not loaded, or none)
  size_t spaces = 0;
};
inline constexpr bool IsVerifiedPlace(const OtherProfileSpaces& other) { return other.spaces > 0 && !other.first_space.empty(); }
inline size_t SpacesElsewhere(const std::vector<OtherProfileSpaces>& others) {
  size_t count = 0;
  for (const OtherProfileSpaces& other : others) count += IsVerifiedPlace(other) ? other.spaces : 0;
  return count;
}
inline std::optional<size_t> LastSpaceDestination(const std::vector<OtherProfileSpaces>& others) {
  for (size_t i = 0; i < others.size(); ++i)
    if (IsVerifiedPlace(others[i])) return i;
  return std::nullopt;
}

// Whether a Space may be removed given how many of the Profile's Spaces are not drafts (counted when the removal is made, not
// when a dialog was opened: a draft made or cancelled since must not change the answer). A draft goes whenever a real Space
// remains; a real Space only while another real Space stays.
inline constexpr bool CanRemoveSpace(size_t spaces_not_draft, bool removing_a_draft) {
  return removing_a_draft ? spaces_not_draft >= 1 : spaces_not_draft >= 2;
}

enum class DeleteMode { kArchive, kMove };

// The dialog's two choices are one exclusive group, whatever views hold them: picking one unpicks the other, and what the
// dialog asks for is read from here, never from either button's own checked state (a button in another parent is not part
// of Chromium's radio grouping, so a stale "checked" cannot decide).
class DeleteChoice {
 public:
  void Pick(DeleteMode mode) { mode_ = mode; }
  DeleteMode mode() const { return mode_; }
  bool MoveChecked() const { return mode_ == DeleteMode::kMove; }
  bool ArchiveChecked() const { return mode_ == DeleteMode::kArchive; }

 private:
  DeleteMode mode_ = DeleteMode::kArchive;  // the Archive is the default
};

struct DeleteAsk {
  bool dialog = false;                 // false: delete at once, no question
  DeleteMode mode = DeleteMode::kArchive;
  std::string move_to;                 // the Space chosen, for kMove
  bool target_gone = false;            // Move was chosen and the Space chosen is not one of the Profile's other Spaces any more: nothing is done
};

// The other Spaces of the Profile a deletion can move to, in the Profile's order (the main Space first as the registry
// lists it); the deleted one and drafts are not among them.
struct MoveSpaceOption {
  std::string id;
  bool draft = false;
};
inline std::vector<std::string> MoveTargets(const std::vector<MoveSpaceOption>& spaces, std::string_view deleted) {
  std::vector<std::string> out;
  for (const MoveSpaceOption& space : spaces)
    if (!space.draft && space.id != deleted) out.push_back(space.id);
  return out;
}

// How many of the Profile's Spaces are real (not drafts), and whether `deleted` is still one of its Spaces: what a deletion
// checks again at the moment it is made.
inline size_t NonDraftSpaces(const std::vector<MoveSpaceOption>& spaces) {
  size_t count = 0;
  for (const MoveSpaceOption& space : spaces) count += space.draft ? 0 : 1;
  return count;
}
inline bool CanCommitDeletion(const std::vector<MoveSpaceOption>& spaces, std::string_view deleted) {
  for (const MoveSpaceOption& space : spaces)
    if (space.id == deleted) return CanRemoveSpace(NonDraftSpaces(spaces), space.draft);
  return false;
}

// Whether `deleted` is the Profile's last real Space (it is one and no other real Space is), and whether it may then go: another Profile has a Space (checked again at the moment the deletion is made, as every delete path does).
inline bool IsLastRealSpace(const std::vector<MoveSpaceOption>& spaces, std::string_view deleted) {
  for (const MoveSpaceOption& space : spaces)
    if (space.id == deleted) return !space.draft && NonDraftSpaces(spaces) == 1;
  return false;
}
// Why a Profile's last Space is not deleted now, from the Profile's registry as it is (every record, drafts included) and the Spaces other Profiles show: it is not the last, a Space is being made in another window (the registry would keep the draft,
// and it must be able to become empty), or no other Profile shows a Space to keep the pages in. Checked before a window moves or a page closes, and again when the Space is taken from the Profile.
enum class LastBlock { kNone, kNotLast, kDraftOpen, kNoPlace };
inline LastBlock LastDeletionBlock(const std::vector<MoveSpaceOption>& spaces, std::string_view deleted, size_t spaces_in_other_profiles) {
  if (!IsLastRealSpace(spaces, deleted)) return LastBlock::kNotLast;
  if (spaces.size() != 1) return LastBlock::kDraftOpen;
  return spaces_in_other_profiles >= 1 ? LastBlock::kNone : LastBlock::kNoPlace;
}
inline bool CanCommitLastDeletion(const std::vector<MoveSpaceOption>& spaces, std::string_view deleted, size_t spaces_in_other_profiles) {
  return LastDeletionBlock(spaces, deleted, spaces_in_other_profiles) == LastBlock::kNone;
}

// Only ONE Space deletion runs at a time across the app (a Profile's last Space hands the window to another Profile first, and two deletions overlapping could take both of the Spaces that were left): a second request while
// one runs is refused with a note, and changes nothing.
inline constexpr bool MayStartDeletion(bool one_running) { return !one_running; }
// A deletion that was started and never finished (the hand-off dropped without a word) stops counting after two minutes, so one lost switch cannot keep every later deletion refused. `started_ms` 0: none was started.
inline constexpr int64_t kDeletionStaleMs = 120000;
inline constexpr bool DeletionRunning(int64_t started_ms, int64_t now_ms) { return started_ms > 0 && now_ms - started_ms < kDeletionStaleMs; }
inline constexpr char16_t kDeleteBusyNote[] = u"Another Space is being deleted. Try again in a moment. Nothing was changed.";

// The same Spaces, in any order, with the same ones being made (drafts).
inline bool SameSpaces(std::vector<MoveSpaceOption> a, std::vector<MoveSpaceOption> b) {
  const auto order = [](const MoveSpaceOption& x, const MoveSpaceOption& y) { return x.id < y.id; };
  std::ranges::sort(a, order);
  std::ranges::sort(b, order);
  return std::ranges::equal(a, b, [](const MoveSpaceOption& x, const MoveSpaceOption& y) { return x.id == y.id && x.draft == y.draft; });
}
// The last Space is removed only if, at the moment it is (after the window moved to another Profile), the Profile's Spaces are exactly what they were when it was chosen (a Space made, deleted or cancelled meanwhile: stop), the window
// really left the Profile, and the Space it moved to is still a real Space (another Profile still shows one: never the last Space of all).
inline bool MayFinishLastDeletion(const std::vector<MoveSpaceOption>& at_start, const std::vector<MoveSpaceOption>& now, std::string_view deleted, bool window_left_profile, bool destination_is_real_space,
                                  size_t spaces_in_other_profiles) {
  return window_left_profile && destination_is_real_space && SameSpaces(at_start, now) && CanCommitLastDeletion(now, deleted, spaces_in_other_profiles);
}
// What the window really did, looked at when the hand-off says it is over (it also says so when the switch was dropped): the window that left is hidden (or gone) and the window of the other Profile is on screen showing the Space it was
// handed to. Otherwise nothing is deleted.
inline constexpr bool HandOffTookEffect(bool source_window_hidden_or_gone, bool destination_visible, bool destination_shows_its_space) {
  return source_window_hidden_or_gone && destination_visible && destination_shows_its_space;
}
inline constexpr char16_t kHandOffDidNotHappenNote[] = u"Nothing was changed. The window did not move to the other Profile.";
// Each deletion that waits for a hand-off has its own token (never 0), and clears the "one is running" guard only while the token is still the latest: a late end of a deletion that had expired must not clear a newer one's guard, nor go on to
// delete behind it.
inline constexpr bool OwnsDeletionGuard(uint64_t latest_token, uint64_t mine) { return mine != 0 && latest_token == mine; }
// A Space another computer deleted is deleted here only if every page of it goes into the Archive: with the Archive unusable (no restore service behind it), or a page it cannot list (a data: document, an
// extension page), the ordinary Delete Space would close that page without a record. The person's own Delete Space is theirs to decide and is left as it is; a deletion that only arrived keeps the Space and
// is tried again later.
inline constexpr bool SyncMayDeleteSpace(bool archive_usable, size_t pages_the_archive_cannot_hold) { return archive_usable && pages_the_archive_cannot_hold == 0; }

// Whether a page shows nothing, so that closing it without a record loses nothing: a new-tab page of Crescent's own (IsSpaceFiller, which looks at the document the tab really committed and at its history), or a
// blank page with no history behind it. The tab's visible address is not enough: an extension's new-tab page shows chrome://newtab, and a blank page with history was somewhere before.
inline constexpr bool PageShowsNothing(bool is_space_filler, bool pinned, bool split, size_t history_entries, bool committed_blank_with_nothing_pending) {
  return is_space_filler || (!pinned && !split && history_entries <= 1 && committed_blank_with_nothing_pending);
}
// A tab that has not loaded (restored and never selected: no committed frame address) shows nothing only if the controller has no saved entry, or its saved last entry is empty or about:blank, and no page is on its way.
// A saved data: or extension address is a page the Archive would skip, so a synced deletion keeps the Space.
inline constexpr bool UnloadedPageShowsNothing(bool has_saved_entry, bool saved_entry_empty_or_blank, bool pending) {
  return !pending && (!has_saved_entry || saved_entry_empty_or_blank);
}
// A Space another computer deleted that is still here is asked for again once a while later (not only a Profile's last one): closing the page that held it back lets it go on that round. So is a Space or folder that is
// to go only when it is empty (kRemoveEmpty, marked deletions), which stays while a page is in it and nothing else asks for another round.
inline constexpr bool SyncDeletionWaits(bool is_a_space_removal, bool is_a_removal_when_empty, bool done) { return (is_a_space_removal || is_a_removal_when_empty) && !done; }

// A Profile's last Space that sync deletes (another computer deleted it) is asked for in every sync round until it is gone, and the deletion can be refused for a while (no other Profile here has a Space to take the
// window, a Space being made, the window that did not move) or take a moment (the window moves first). So the same Space is tried once in a few minutes, not once a round: no note is repeated, nothing is worked out again.
inline constexpr int64_t kSyncDeletionRetryMs = 5 * 60 * 1000;
inline constexpr bool MaySyncTryDeletion(int64_t last_try_ms, int64_t now_ms) { return last_try_ms == 0 || now_ms - last_try_ms >= kSyncDeletionRetryMs || now_ms < last_try_ms; }

inline constexpr char16_t kLastSpaceChangedNote[] = u"Nothing was deleted. The Space, or the Space you moved to, changed while it was being deleted. Try again.";

// Library > Archived Tabs also lists what the Profiles with no Spaces ("Not used": their last Space was deleted) still have in their Archive, each under a small header with the Profile's name; restoring one opens its page, or its split view, in
// the window's own Space. The Profiles that count are the ones the Settings list calls Not used.
inline constexpr bool ListsArchiveAsNotUsed(size_t spaces_of_profile) { return spaces_of_profile == 0; }
inline std::u16string NotUsedArchiveHeader(std::u16string_view profile_name) { return u"From “" + std::u16string(profile_name) + u"”"; }

// What the menu does when Delete Space is chosen: nothing to ask when the Space holds no pins.
inline DeleteAsk AskBeforeDeleting(const SpaceHoldings& holdings) {
  DeleteAsk ask;
  ask.dialog = SpaceHasPins(holdings);
  return ask;
}

// The deletion the dialog's choice makes. A move needs a target that is still one of the Profile's other Spaces; a
// target gone since the dialog opened is NOT replaced by the Archive (the person chose to keep these pages in a Space, not to archive them):
// `target_gone` says so, and the caller deletes nothing, leaves the Space as it is and says why.
inline DeleteAsk ConfirmedDeletion(DeleteMode chosen, std::string_view target, const std::vector<MoveSpaceOption>& spaces,
                                   std::string_view deleted) {
  DeleteAsk ask;
  ask.dialog = true;
  if (chosen != DeleteMode::kMove) return ask;
  for (const std::string& id : MoveTargets(spaces, deleted)) {
    if (id == target) {
      ask.mode = DeleteMode::kMove;
      ask.move_to = id;
      return ask;
    }
  }
  ask.target_gone = true;
  return ask;
}

// Move waits for a running import (its batches make pins in the Space the tabs leave, and its pairs are joined when it ends): the dialog then offers the Archive only, and a Move asked all the same
// changes nothing and says so.
inline constexpr char16_t kMoveWaitsForImport[] = u"An import is still running, so its tabs cannot be moved yet. You can archive them, or move them when the import has finished.";
inline constexpr char16_t kMoveRefusedImportRunning[] = u"An import is still running. Nothing was changed; delete the Space again when the import has finished.";
inline bool MoveOffered(size_t targets, bool import_running) { return targets > 0 && !import_running; }

// Delete Space -> Move is made only of operations the app already has, done in this order on this computer (owner decision 2026-12-13): pending imported pins and splits are made native; each folder
// is made as an ordinary new folder in the target Space (name, nesting, order, collapsed state, sort and Live Folder feed kept here); each pin and split view is moved into its new folder or the target's top
// level, as Move to Space does; Today tabs are moved the same way; the old folders are removed; the Space is removed LAST. Nothing in it needs a special rule on another computer or a phone.
enum class MoveSpaceStep { kMakePending, kCreateFolders, kMovePins, kMoveToday, kRemoveFolders, kRemoveSpace };

// Whether `steps` (the ones a Move did, in the order it did them) follow that order: never backwards, none twice, and the old folders and the Space removed only after the moves. (kCreateFolders may be
// absent: a Profile too near the folder limit for the old and the new folders at once makes them in the same write that removes the old ones.)
inline bool MoveSpaceStepsInOrder(const std::vector<MoveSpaceStep>& steps) {
  bool removed_space = false;
  for (size_t i = 0; i < steps.size(); ++i) {
    if (removed_space) return false;  // the Space goes last
    if (i > 0 && steps[i] <= steps[i - 1]) return false;
    if (steps[i] == MoveSpaceStep::kRemoveFolders || steps[i] == MoveSpaceStep::kRemoveSpace) {
      bool moved = false;
      for (size_t j = 0; j < i; ++j) moved = moved || steps[j] == MoveSpaceStep::kMovePins;
      if (!moved) return false;
    }
    removed_space = steps[i] == MoveSpaceStep::kRemoveSpace;
  }
  return true;
}

// The Space and its old folders are removed only when every move was made: `not_moved` counts the tabs still in the Space, the pins a move put in the wrong folder and the pins no window took.
inline constexpr bool MayRemoveSourceSpace(size_t not_moved) { return not_moved == 0; }

// Where a pane of a split view the Move had to make is seen: one sighting per pinned tab that holds the pane's page, in any window of the Profile (the same page may be held by several windows). `pane` is the
// pane's place in the split, `window` the window (any number) and `split` the native split view it is in (any number, -1 when it is a plain pin).
struct PaneSighting {
  size_t pane = 0;
  int window = -1;
  int split = -1;
};
struct SplitSightings {
  size_t panes = 0;  // how many panes the split has
  std::vector<PaneSighting> seen;
};

// Whether these panes are ONE native split view: some single split view in some single window holds every pane. Decided per native split, so that a plain copy of one pane in another window never
// counts against a window that did join its own copies (plain A in window 1, A|B joined in window 2: joined); two plain pins side by side, or a pane only another window's split holds, are not one.
inline bool PanesAreOneSplit(const SplitSightings& split) {
  if (split.panes < 2) return false;
  for (const PaneSighting& first : split.seen) {
    if (first.split < 0) continue;
    size_t held = 0;
    for (size_t pane = 0; pane < split.panes; ++pane) {
      for (const PaneSighting& s : split.seen) {
        if (s.pane == pane && s.window == first.window && s.split == first.split) {
          ++held;
          break;
        }
      }
    }
    if (held == split.panes) return true;
  }
  return false;
}

// How many of the split views a Move had to rebuild are not one native split view now. They count as moves not made (MayRemoveSourceSpace): the Space stays, with its split record.
inline size_t SplitsNotJoined(const std::vector<SplitSightings>& expected) {
  size_t not_joined = 0;
  for (const SplitSightings& split : expected) not_joined += PanesAreOneSplit(split) ? 0 : 1;
  return not_joined;
}

// An imported split view the import still records as not made (its record is not marked made) whose Space is this one, and whose panes are all open as plain pins now: a Move that moved both tabs but could
// not join them (a pane another window holds) leaves exactly this behind, with nothing pending. Such a record is something the Space still holds (Delete asks, and does not retire it as an empty Space's), and
// a Move tries the join again, in one window, once every pane is one plain pin in one place (`one_place`: one Space and one folder).
struct UnjoinedSplit {
  bool record_made = false;
  bool in_space = false;
  size_t panes = 0;
  size_t plain_open = 0;  // panes open as a plain pinned tab (not in a split view)
};
inline bool SplitRecordHeld(const UnjoinedSplit& split) {
  return !split.record_made && split.in_space && split.panes >= 2 && split.plain_open == split.panes;
}
inline bool SplitJoinRetried(const UnjoinedSplit& split, bool one_place) { return SplitRecordHeld(split) && one_place; }

// A deletion that asked for a move to a Space that is gone: told so, unless the Space to delete is gone too (nothing is asked of it then). With two real Spaces the one chosen going also makes the
// deleted one the last, which is no reason to say nothing.
inline bool ShouldTellTargetGone(const DeleteAsk& ask, const std::vector<MoveSpaceOption>& spaces, std::string_view deleted) {
  if (!ask.target_gone) return false;
  for (const MoveSpaceOption& space : spaces)
    if (space.id == deleted) return true;
  return false;
}

// The choice the popup starts on: the first other Space, so that a "Move" picked straight away has a place.
inline std::optional<std::string> DefaultMoveTarget(const std::vector<MoveSpaceOption>& spaces, std::string_view deleted) {
  const auto targets = MoveTargets(spaces, deleted);
  if (targets.empty()) return std::nullopt;
  return targets.front();
}

// The dialog's text. The title names the Space in typographic quotes; the line says what the choice does.
inline std::u16string DeleteSpaceTitle(std::u16string_view name) {
  return u"Delete your “" + std::u16string(name) + u"” Space?";
}
// The line follows the choice: the Archive, or the Space the tabs and folders move to.
inline std::u16string DeleteSpaceLine(DeleteMode mode, std::u16string_view target_name = {}) {
  if (mode != DeleteMode::kMove) return u"This will archive all the tabs and folders inside it.";
  if (target_name.empty()) return u"Its tabs and folders move, as they are, to the Space you choose.";
  return u"Its tabs and folders move to “" + std::u16string(target_name) + u"”.";
}

// The Spaces deleted as a Profile's last (kProfileTrashedSpacePref): comma-separated ids, newest last, at most 32. Each stays named until it is long gone, so that a second deletion before the first was
// sent (sync offline: delete the last Space, open the Profile again, delete its new Home) does not drop the first one's Hub check (PublishSnapshot::removed_spaces).
inline constexpr size_t kTrashedSpacesKept = 32;
inline std::vector<std::string> TrashedSpaces(const std::string& value) {
  std::vector<std::string> out;
  size_t start = 0;
  while (start <= value.size()) {
    const size_t comma = value.find(',', start);
    const std::string one = value.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
    if (!one.empty() && std::find(out.begin(), out.end(), one) == out.end()) out.push_back(one);
    if (comma == std::string::npos) break;
    start = comma + 1;
  }
  return out;
}
inline std::string AddTrashedSpace(const std::string& value, const std::string& id) {
  std::vector<std::string> spaces = TrashedSpaces(value);
  if (!id.empty() && id.find(',') == std::string::npos) {
    spaces.erase(std::remove(spaces.begin(), spaces.end(), id), spaces.end());
    spaces.push_back(id);
  }
  if (spaces.size() > kTrashedSpacesKept) spaces.erase(spaces.begin(), spaces.end() - kTrashedSpacesKept);
  std::string out;
  for (const std::string& one : spaces) out += (out.empty() ? "" : ",") + one;
  return out;
}

}  // namespace crescent
