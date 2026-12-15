// Copyright 2026 Crescent Authors. MIT License.
// Importing into the default Profile during first setup (docs/plans/onboarding-first-pull.md, part B and "B1/B2"): which source Profile takes Default, when Default may be used at all, how the commit
// fails, retries and is undone, and where the Welcome folder goes. Pure (no Chromium types), so that browser_import_smoke checks every rule without a browser.
//
// Why: Welcome used to leave an empty "Your Crescent" Profile beside the imported ones. During genuine first setup the FIRST eligible source Profile is imported into Default in place instead; later
// sources become new Profiles as before. Default keeps what makes it Default: its sign-in, its Hub id (`crescent.profile_id`), the import journal (`crescent.import_jobs`) and Welcome's own
// prefs. It is never deleted, never made ephemeral and never omitted: a failed import rolls it back to what it was.
#ifndef CRESCENT_IMPORT_DEFAULT_POLICY_H_
#define CRESCENT_IMPORT_DEFAULT_POLICY_H_

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace crescent::import_default {

// ---- Is Default untouched? ----
// The Profile's own check, from its prefs and stores: it needs no window (the sync's starter test does, mac_sync_policy.h IsStarterProfile) because in the first-run window there is none.
struct ProfileFacts {
  bool regular = true;
  bool readable = true;                // the registry and the folders read, and the prefs are the person's to write
  size_t spaces = 0;                   // Spaces in the registry (0: never initialised)
  bool first_space_untouched = true;   // its Space, if any, is still the one the browser made (name, icon and colour as made)
  size_t folders = 0;                  // sidebar folders other than the local Welcome folder
  size_t pins = 0, favorites = 0;      // pinned pages, kept by the Profile or live in a window
  size_t bookmarks = 0;
  size_t extensions = 0;
  bool has_import_library = false;     // an import already left its library here
};
inline bool IsPristine(const ProfileFacts& p) {
  return p.regular && p.readable && p.spaces <= 1 && p.first_space_untouched && p.folders == 0 && p.pins == 0 && p.favorites == 0 && p.bookmarks == 0 && p.extensions == 0 && !p.has_import_library;
}

// ---- Which source takes Default ----
// Kept in Default's own prefs (`crescent.import_in_place`) so that a retry, a restart and the second Welcome import sheet all see the same answer.
enum class Phase { kNone, kReserved, kCommitted };
struct State {
  Phase phase = Phase::kNone;
  std::string token;  // the source Profile's token (browser_import.h "source_token") that holds Default
  bool operator==(const State&) const = default;
};
struct Setup {
  bool welcome_run = false;           // the sheet was opened by Welcome's own page (an auto run), not by Settings
  bool onboarding_completed = false;  // `crescent.onboarding.completed` of the Profile the sheet belongs to
};
struct Candidate {
  std::string token;
  bool eligible = false;  // something of it is left to bring (its Spaces and pages are not all left out)
  bool skipped = false;   // the person unticked it
};
enum class Target { kDefaultInPlace, kNewProfile };
struct Decision {
  Target target = Target::kNewProfile;
  State next;
};
inline Decision Decide(const State& state, const Setup& setup, bool pristine, const Candidate& candidate) {
  Decision decision;
  decision.next = state;
  if (!candidate.eligible || candidate.skipped || candidate.token.empty()) return decision;
  // The source that holds Default keeps it: a retry after a failure and a later update of the same source both go back in place.
  if (state.phase != Phase::kNone && state.token == candidate.token) {
    decision.target = Target::kDefaultInPlace;
    return decision;
  }
  if (state.phase != Phase::kNone) return decision;  // another source has it: this one is a new Profile, as before
  // The first eligible, not-skipped source, only in genuine first setup and only while Default is untouched.
  if (setup.welcome_run && !setup.onboarding_completed && pristine) {
    decision.target = Target::kDefaultInPlace;
    decision.next = {Phase::kReserved, candidate.token};
  }
  return decision;
}
inline State Committed(const State& state) { return state.phase == Phase::kReserved ? State{Phase::kCommitted, state.token} : state; }
inline State RolledBack(const State&) { return State(); }

// ---- Commit, failure, retry ----
// The steps of an import into Default, in order. Nothing is published to the Hub before the last, and not before the commit is on disk: the state "committed" is saved (and read back) BEFORE the gate opens,
// because after a crash a reservation that is still on disk is rolled back, and what was published in between would reach the Hub as deletions. Bookmarks are "started" before the first is added: a
// bookmark operation that fails after some bookmarks were added still has those to remove.
enum class Step { kCaptured, kGated, kOrganizationWritten, kJournalSaved, kBookmarksStarted, kBookmarksAdded, kPrefsSaved, kCommitSaved, kReleased };
inline constexpr Step kSteps[] = {Step::kCaptured, Step::kGated, Step::kOrganizationWritten, Step::kJournalSaved, Step::kBookmarksStarted, Step::kBookmarksAdded, Step::kPrefsSaved, Step::kCommitSaved, Step::kReleased};

struct Rollback {
  bool restore_organization = false;  // the registry, folders, emoji, theme and name Default had before
  bool drop_journal_entry = false;    // `crescent.import_jobs` forgets the token
  bool remove_bookmarks = false;      // the bookmarks this attempt added (or began to add)
  bool drop_library = false;          // `crescent.imported_library`
  bool open_gate = false;             // Default may be read and published again
  bool make_ephemeral = false;        // never, for Default
  bool state_none = false;            // the reservation is given up: a retry decides again
  bool operator==(const Rollback&) const = default;
};
// What undoes an attempt that failed after `last_done` (nullopt: it failed before anything was done, and there is nothing to undo).
inline Rollback RollbackAfter(std::optional<Step> last_done) {
  Rollback rollback;
  if (!last_done) return rollback;
  rollback.state_none = true;
  rollback.open_gate = *last_done >= Step::kGated;
  const bool written = *last_done >= Step::kOrganizationWritten;
  rollback.restore_organization = written;
  rollback.drop_library = written;
  rollback.drop_journal_entry = written;
  rollback.remove_bookmarks = *last_done >= Step::kBookmarksStarted;
  return rollback;
}
// A failed save of a NEW Profile leaves it ephemeral and omitted (it is not published); Default is neither: it is rolled back and left as it was.
inline bool MarksEphemeralOnFailure(Target target) { return target == Target::kNewProfile; }
// The import reads and publishes Default again only once everything was saved AND the commit is durable.
inline bool PublishableAfter(Step last_done) { return last_done == Step::kReleased; }
inline bool MayRelease(Step last_done) { return last_done >= Step::kCommitSaved; }
inline bool Gated(Step last_done) { return last_done >= Step::kGated && last_done < Step::kReleased; }
// What a Profile that starts finds in its prefs, with no import running in this process: "reserved" is an import that never committed (rolled back at once, and Default is held back from sync until it
// is); "committed" is a finished one.
inline bool NeedsRecovery(Phase phase, bool import_running_here) { return phase == Phase::kReserved && !import_running_here; }

// What an in-place import writes, and what it must never touch (Default keeps its sign-in, Hub id, import journal and Welcome prefs).
inline constexpr std::string_view kWrittenPrefs[] = {"crescent.workspace_registry", "crescent.sidebar_folders", "crescent.imported_library", "crescent.profile_emoji", "crescent.import_in_place",
                                                     "crescent.import_in_place_undo"};
inline constexpr std::string_view kKeptPrefs[] = {"crescent.profile_id", "crescent.import_jobs", "crescent.onboarding.library", "crescent.onboarding.completed"};
inline bool WritesPref(std::string_view name) { return std::find(std::begin(kWrittenPrefs), std::end(kWrittenPrefs), name) != std::end(kWrittenPrefs); }

// ---- Saved passwords: Undo keeps them ----
// Removing a saved password safely needs a transaction in the password store that does not exist (a password or a note the person edits at the very moment Undo runs could be deleted), and proving a login
// unchanged would need a value derived from the password kept in ordinary preferences. So Undo never removes a saved password and nothing password-derived is recorded: the receipt holds only HOW MANY saved
// passwords the import added, and Undo says that many were kept and where to remove them. Receipts of older builds held a fingerprint of each login (a plain SHA-256, then an HMAC under a sealed key): they are
// removed wherever they are found (import_persistence.h: ScrubLegacyLoginRecords).
inline constexpr char kEntryUnit = '\x1f';
// What Undo says about the imported passwords it left alone.
inline std::string KeptLoginsNote(size_t count) {
  if (count == 0) return std::string();
  return std::to_string(count) + (count == 1 ? " saved password from the import was kept" : " saved passwords from the import were kept") + ". You can remove " + (count == 1 ? "it" : "them") + " in Settings \u203a Passwords.";
}

// ---- Undo ----
// Saved with the import (`crescent.import_in_place_undo`): what Default was and what the import added, entry by entry (each page icon the import stored is recorded, so that each can be removed on its own;
// the recorded entries are written BEFORE they are stored, so a crash in between still has them). Saved passwords are only counted.
struct UndoRecord {
  std::string token;
  std::string name_before, name_imported;
  std::string icon_before, icon_imported;
  std::vector<std::string> spaces_added, folders_added, bookmarks_added;
  std::vector<std::string> icon_pages;   // the pages whose icon the import stored
  size_t logins_added = 0;               // how many saved passwords the import added (a number only): Undo keeps them and says so
  std::string starter_space;             // the Space the browser had made (its id), "" when Default had none yet
};
struct NowFacts {
  std::string name, icon;
  std::vector<std::string> spaces, folders, bookmarks;  // ids present now
};
struct UndoPlan {
  bool restore_name = false, restore_icon = false;
  std::vector<std::string> remove_spaces, remove_folders, remove_bookmarks;
  std::vector<std::string> remove_icon_pages;
  size_t logins_kept = 0;              // imported saved passwords Undo leaves in the store; Undo says how many
  bool reinitialize_registry = false;  // no Space is left: Default gets its starter Home again
  bool forget_library = true, forget_journal = true;
  bool state_none = true;
};
inline std::vector<std::string> Present(const std::vector<std::string>& added, const std::vector<std::string>& now) {
  std::vector<std::string> out;
  for (const std::string& id : added) {
    if (std::find(now.begin(), now.end(), id) != now.end()) out.push_back(id);
  }
  return out;
}
// Removal is by the ids the import RECORDED, never by the ones found now: a first attempt that removed the bookmarks in memory and then failed to write the file leaves none to find on the retry, and a retry that
// passed none would report success with the file still holding them. The bookmark model's own mark check (uuid + import meta) keeps the person's own bookmarks out of it.
inline std::vector<std::string> BookmarksToRemove(const UndoRecord& record) { return record.bookmarks_added; }
// Undo removes what the import added and restores what it renamed, where later edits allow: a Space, folder or bookmark the person made since stays; a name or icon they changed since stays. Every page
// icon the import stored goes, one entry at a time; saved passwords stay.
inline UndoPlan PlanUndo(const UndoRecord& record, const NowFacts& now) {
  UndoPlan plan;
  plan.restore_name = now.name == record.name_imported && record.name_before != record.name_imported;
  plan.restore_icon = now.icon == record.icon_imported && record.icon_before != record.icon_imported;
  plan.remove_spaces = Present(record.spaces_added, now.spaces);
  plan.remove_folders = Present(record.folders_added, now.folders);
  plan.remove_bookmarks = BookmarksToRemove(record);  // (all the recorded ones: see BookmarksToRemove)
  plan.remove_icon_pages = record.icon_pages;
  plan.logins_kept = record.logins_added;
  plan.reinitialize_registry = plan.remove_spaces.size() >= now.spaces.size();
  return plan;
}

// ---- Taking out what the import stored: only what is still what it wrote ----
// A page's icon is recorded as the VALUE WRITTEN, before it is stored: the icon's address AND a fingerprint of its bytes for the page it was stored for (an icon is public page content, not a secret). The previous
// value was none: the import stores an icon only for a page that has none. Undo asks the store what the entry is NOW and removes it only when that is still exactly what the import wrote: a refreshed icon at the
// same address (different bytes) is the page's own. A time or an address alone proves neither. (Saved passwords are not taken out at all: see above.)
struct IconEntry {
  std::string page, icon, fingerprint;  // fingerprint: a hash of the icon's stored bytes (never empty)
  bool operator==(const IconEntry&) const = default;
};
inline std::string IconEntryText(const IconEntry& entry) { return entry.page + kEntryUnit + entry.icon + kEntryUnit + entry.fingerprint; }
inline std::optional<IconEntry> ParseIconEntry(const std::string& text) {
  const size_t first = text.find(kEntryUnit);
  const size_t second = first == std::string::npos ? std::string::npos : text.find(kEntryUnit, first + 1);
  if (first == std::string::npos || second == std::string::npos || first == 0 || second == first + 1 || second + 1 >= text.size() || text.find(kEntryUnit, second + 1) != std::string::npos) return std::nullopt;  // (an entry that does not say what was written cannot be checked: it stays)
  return IconEntry{text.substr(0, first), text.substr(first + 1, second - first - 1), text.substr(second + 1)};
}
// `current`: the address and the fingerprint of the icon the page has now, nullopt when it has none. Removed only when BOTH are what the import wrote.
struct IconNow {
  std::string icon, fingerprint;
};
inline bool IconRemovable(const IconEntry& entry, const std::optional<IconNow>& current) {
  return current && !entry.fingerprint.empty() && current->icon == entry.icon && current->fingerprint == entry.fingerprint;
}
// What a store that cannot be asked means: an entry that was RECORDED needs its store. A store that is unavailable (not created, shut down, an error answer) is "retry later" and keeps the receipt, never "nothing
// to remove". Only a store that answered, with the entry gone, is done.
enum class StoreAnswer { kNoEntries, kUnavailable, kEntryGone, kEntryStill };
inline bool StoreStepConfirmed(StoreAnswer answer) { return answer == StoreAnswer::kNoEntries || answer == StoreAnswer::kEntryGone; }
// The receipt (the undo record and the reservation) is cleared only after the bookmarks the import added are confirmed gone: the model had loaded and the bookmarks file holds the removal.
inline bool ReceiptMayClear(bool bookmark_model_loaded, bool bookmarks_flushed) { return bookmark_model_loaded && bookmarks_flushed; }

// ---- Undo: the sidebar's layout ----
// The import replaced Default's registry and folders; the Welcome folder was re-homed in the first imported Space and the person may have added Spaces, folders and nests since. Undo gives back the starter
// organisation (Default's own Home Space, the Welcome folder in it with its references), removes the imported folders and Spaces, and never deletes anything the person made: a folder of theirs in an
// imported Space moves to the starter Space (out of the way), and a folder of theirs inside an imported folder moves to the top of its Space.
struct FolderRec {
  std::string id, space_id, parent_id;
  bool welcome = false;   // the local Welcome folder
  bool operator==(const FolderRec&) const = default;
};
struct FolderMove {
  std::string id, space_id, parent_id;
  bool operator==(const FolderMove&) const = default;
};
struct LayoutNow {
  std::vector<std::string> spaces;     // registry Space ids, in order
  std::vector<FolderRec> folders;      // folders, in order
  std::string welcome_space;           // the Space Welcome's own references name ("" none)
};
struct LayoutPlan {
  std::vector<std::string> remove_spaces, remove_folders;
  std::vector<FolderMove> moves;       // folders of the person's (and the Welcome folder) that change Space or parent
  bool restore_starter = false;        // the starter Space is put back at the front of the registry
  bool new_home = false;               // there is no starter and no Space of the person's left: Default gets a new Home, and `home` is its id once made
  std::string home;                    // where the Welcome folder and the person's folders from imported Spaces go ("" when new_home)
  bool rehome_welcome_refs = false;    // Welcome's references (its Space, its pending pins) point at `home`
  bool operator==(const LayoutPlan&) const = default;
};
inline bool Contains(const std::vector<std::string>& ids, const std::string& id) { return std::find(ids.begin(), ids.end(), id) != ids.end(); }
inline LayoutPlan PlanUndoLayout(const UndoRecord& record, const LayoutNow& now) {
  LayoutPlan plan;
  plan.remove_spaces = Present(record.spaces_added, now.spaces);
  std::vector<std::string> kept;
  for (const std::string& space : now.spaces) {
    if (!Contains(plan.remove_spaces, space)) kept.push_back(space);
  }
  if (!record.starter_space.empty()) {
    plan.restore_starter = !Contains(now.spaces, record.starter_space);
    plan.home = record.starter_space;
  } else if (!kept.empty()) {
    plan.home = kept.front();
  } else {
    plan.new_home = true;
  }
  // The folders the import added, that are still there, go.
  std::vector<std::string> imported_folders;
  for (const FolderRec& folder : now.folders) {
    if (Contains(record.folders_added, folder.id) && !folder.welcome) imported_folders.push_back(folder.id);
  }
  plan.remove_folders = imported_folders;
  auto in_removed_space = [&](const FolderRec& folder) { return Contains(plan.remove_spaces, folder.space_id) || !Contains(now.spaces, folder.space_id); };
  auto parent_removed = [&](const FolderRec& folder) { return !folder.parent_id.empty() && Contains(imported_folders, folder.parent_id); };
  for (const FolderRec& folder : now.folders) {
    if (Contains(imported_folders, folder.id)) continue;
    if (folder.welcome) {
      // Back in the starter Space, at the top level, whichever imported Space it was carried to.
      if (in_removed_space(folder) || parent_removed(folder)) plan.moves.push_back({folder.id, plan.home, std::string()});
      continue;
    }
    if (in_removed_space(folder)) {
      // The person's own folder in an imported Space: out of the way, into the starter Space. Its parent stays when the parent is theirs too (it moves with it).
      const bool parent_stays = !folder.parent_id.empty() && !Contains(imported_folders, folder.parent_id);
      plan.moves.push_back({folder.id, plan.home, parent_stays ? folder.parent_id : std::string()});
    } else if (parent_removed(folder)) {
      plan.moves.push_back({folder.id, folder.space_id, std::string()});
    }
  }
  plan.rehome_welcome_refs = !now.welcome_space.empty() && (Contains(plan.remove_spaces, now.welcome_space) || !Contains(now.spaces, now.welcome_space));
  return plan;
}

// ---- The Welcome folder ----
// After the import commits, the Welcome folder is seeded in the first Space of Default's registry (the first imported Space: import keeps the source's order), at the top, and that Space is selected
// before the guide opens.
inline std::string WelcomeSpace(const std::vector<std::string>& registry_space_ids) { return registry_space_ids.empty() ? std::string() : registry_space_ids.front(); }
struct FolderRef {
  std::string id, space_id;
  bool operator==(const FolderRef&) const = default;
};
// Folder creation appends; the Welcome folder goes to the front of the list (a folder with no placement sits at the top of its Space's list, and the list's order is the order among folders).
inline std::vector<FolderRef> WelcomeFolderFirst(std::vector<FolderRef> folders, const std::string& welcome_id) {
  const auto at = std::find_if(folders.begin(), folders.end(), [&](const FolderRef& folder) { return folder.id == welcome_id; });
  if (at != folders.end() && at != folders.begin()) std::rotate(folders.begin(), at, at + 1);
  return folders;
}
// The Space the browser selects before the guide opens: Welcome's, when there is one.
inline std::string SpaceToSelect(const std::string& welcome_space, const std::string& active_space) { return welcome_space.empty() ? active_space : welcome_space; }

}  // namespace crescent::import_default

#endif  // CRESCENT_IMPORT_DEFAULT_POLICY_H_
