// Copyright 2026 Crescent Authors. MIT License.
// Deleting a Profile (docs/plans/profile-settings-parity.md, decisions A1 and A2; docs/plans/profile-delete-and-snooze-integration.md): the rules that are pure. What the person types to
// confirm, what the dialog says goes, whether Spaces are offered a choice, what is done when the send before the delete keeps failing, and the host's list of Profiles it has deleted
// (kept apart from the publisher's record). Checked by profile_delete_smoke; the dialog is crescent/profile_delete_view.cc and the lifecycle is crescent/phone_sync.cc.
#ifndef CRESCENT_PROFILE_DELETE_POLICY_H_
#define CRESCENT_PROFILE_DELETE_POLICY_H_

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/time/time.h"
#include "base/values.h"

namespace crescent {

// ---- The confirmation ----

// The name the dialog shows and asks for: the Profile's own, or "Profile" when it has none (as Settings' list shows it).
std::u16string ProfileDisplayName(std::u16string_view name);

// Whether `typed` is the shown name: character for character, case-sensitive, nothing trimmed, with both in Unicode NFC (an "é" typed as two code points is the "é" of one).
bool TypedNameMatches(std::u16string_view typed, std::u16string_view shown);

// What goes with the Profile, as the dialog counts it. A Profile with no window open (`windows_open` false) has no open tabs to count, and the pins it has are the ones the browser keeps for it
// (none known for a Profile never opened since the browser started): the sentence says so instead of printing a 0.
struct ProfileCounts {
  size_t spaces = 0, extensions = 0;
  // `pins` are the pins a Space move carries; Favorites belong to the Profile and are not among them (see ConfirmationText).
  std::optional<size_t> pins, favorites, open_tabs, passwords;  // not known: left out of the sentence, never shown as 0
  size_t snapshots = 0;  // the saved pages (snapshots) its pins, kept pins and windows hold: they cannot be moved to another Profile (MayMoveSpaces)
  size_t imported = 0;   // the imported pages never opened (a Today page or a pin an import recorded and that is not a tab yet): they cannot be moved either (MayMoveSpaces)
  bool windows_open = true;
  bool operator==(const ProfileCounts&) const = default;
};
// "This permanently erases this Profile's cookies, history, saved passwords and extensions from this computer: 3 Spaces, 12 pins, 2 Favorites, 5 open tabs, 2 saved passwords, 1 extension.
// Nothing can bring it back." (a count of 1 is singular; passwords that were not counted are named without a number). Our own words; the computer, never "Mac". With no window open it counts
// the pins the browser keeps (or leaves them out when none are known) and says that its open tabs are not counted. Favorites are per Profile (owner's decision for this build): a move of the
// Spaces never carries them, so the sentence says that they are removed with the Profile, whatever is chosen for the Spaces.
std::u16string ConfirmationText(const ProfileCounts& counts);

// Whether a Profile can be deleted: never the last one (a browser always has one). `profiles` is ProfilesThatCount, the Profile being asked about included.
bool CanDeleteProfile(size_t profiles);
std::u16string LastProfileNote();

// A set of things that are going on, each once (the deletions that have been confirmed and are not certain or called off yet, by the Profile's folder; the moves of a Space, by folder and
// Space). Begin is false when the key is there already.
class InProgress {
 public:
  InProgress();
  ~InProgress();
  bool Begin(const std::string& key) { return keys_.insert(key).second; }
  void End(const std::string& key) { keys_.erase(key); }
  bool Contains(const std::string& key) const { return keys_.count(key) > 0; }
  size_t size() const { return keys_.size(); }

 private:
  std::set<std::string> keys_;
};

// What the browser knows of each Profile (ProfileAttributesStorage), by its folder.
struct ProfileFacts {
  std::string folder;
  bool omitted = false, ephemeral = false, marked_for_deletion = false;
};
// The Profiles a person could still use: not one being made (omitted), not one that goes when the browser quits, not one Chromium has marked for deletion and not one whose deletion has
// been confirmed (`deleting`). Chromium removes a Profile's entry only after the mark, and an import in progress is listed but not usable, so the browser's own count is no answer to "is
// this the last one". Two dialogs on the last two Profiles can both pass the check if they do not count each other.
size_t ProfilesThatCount(const std::vector<ProfileFacts>& profiles, const InProgress& deleting);
// Whether Spaces may be moved into this Profile: not one whose deletion has been confirmed or scheduled by Chromium (`deleting`), and not one Chromium has marked for deletion (a Space moved in would be
// deleted with it).
bool MayReceiveSpaces(const std::string& folder, const InProgress& deleting, bool marked_for_deletion = false);

// What a Profile holds that a delete would remove unseen: the ids of its Spaces and folders and the identities of its pins (Favorites are not pins: they are removed with the Profile and counted
// on their own). Compared by identity and not by count: a pin replaced by another during the send before the delete is something that arrived.
struct Content {
  std::set<std::string> spaces, folders, pins;
  // The saved pages (snapshot ids) its pages show and the imported pages never opened (node ids): what a move cannot carry, and what a deletion removes unseen when it arrives after the person confirmed
  // (a snapshot viewer opened in a popup, or in a Today tab of the replacement Home, while the send before the delete waits).
  std::set<std::string> snapshots, imported;
  // The identities of the pages open in the Profile's windows (a Today page too, in any window), except Favorites (which belong to the Profile and are counted apart) and a New Tab page that shows nothing.
  // A page that was not open when the person confirmed is something that arrived (a tab opened in another window during the send); one closed meanwhile is not.
  std::set<std::string> tabs;
  // Of those, the ones in normal windows: the pages of Spaces, which a move carries or closes. (A popup's or an app window's page is in no Space: a move leaves it, the delete closes it with the Profile's
  // windows, and it is compared as an arrival only.)
  std::set<std::string> space_tabs;
  bool operator==(const Content&) const = default;
};
// Whether something is in the Profile now that was not when the person confirmed: a Space, a folder, a pin, an open page, a saved page or an imported page never opened whose id is not among `confirmed`'s. Anything
// that has is shown again, never deleted unseen.
bool ContentArrived(const Content& confirmed, const Content& now);
// The pages open in a Profile, whatever the window: a normal one, a popup, an app window (a page of the Profile that is in no Space too). A Favorite belongs to the Profile and is counted apart, and a page
// that shows nothing (an empty address, a New Tab page) is nothing to lose; every other page is identified by its identity. The final check before the delete, and the check at the start of a move, both
// compare these (a page opened in a popup during the send is as much something that arrived as one opened in a normal window).
enum class WindowKind { kNormal, kPopup, kApp, kOther };
struct OpenTabFacts {
  std::string identity;
  bool favorite = false;
  bool shows_nothing = false;
};
struct OpenWindowFacts {
  WindowKind kind = WindowKind::kNormal;
  std::vector<OpenTabFacts> tabs;
};
enum class WindowsCounted { kAll, kNormalOnly };
std::set<std::string> OpenPageIdentities(const std::vector<OpenWindowFacts>& windows, WindowsCounted which);
// Whether a page is open now that the person had not confirmed (`open_now`: OpenPageIdentities), at the start of a move, before anything is closed: the moves that came before closed pages of the
// Profile, a move's window opens the pins the Profile keeps (those are the confirmed pins), so what counts is an identity that is neither among the confirmed pages nor the confirmed pins.
bool PagesArrivedBeforeMove(const Content& confirmed, const std::set<std::string>& open_now);
// What the person is told when a move is stopped for it: nothing was deleted, and what a move does not carry.
std::u16string PageArrivedBeforeMoveNote();
// Whether anything is left in a Profile after every one of its Spaces moved out: a Profile keeps one empty Space (its id is not known beforehand), so what is left is more than one Space, a
// folder, a pin, an open page of a Space (a normal window's), a saved page or an imported page never opened (none of which a move leaves: every page of every Space is carried or closed, and those Spaces are not moved).
// `left_space` is the Space the Profile kept when the last move was done (its id is not known before that; nullopt right then): the one Space it may still have, and only that one, so a Space made
// meanwhile that replaced it is something that stayed, not an empty Home.
bool LeftAfterEveryMove(const Content& now, const std::optional<std::string>& left_space);

// ---- What happens to the Spaces ----

// Whether the Profile's Spaces hold anything a move would carry: a pin or a folder, a page open (not a Favorite: those stay with the Profile), or pins that are not known (a Profile never
// opened since the browser started: asked about, not assumed empty).
bool SpacesHoldContent(std::optional<size_t> pins_without_favorites, size_t folders, bool real_tab_open);

// Whether the dialog asks what happens to the Profile's Spaces: not when it holds only an empty Space (a Profile always keeps one, so an empty Home is not worth a question).
bool OffersSpaceChoice(size_t space_count, bool any_space_has_content);

// A saved page (snapshot) is a file in the folder of the Profile it was taken in, and the viewer reads it from the Profile it is open in. A pin cannot be separated from its file, and the file is not
// carried (the carry was taken out after seven reviews of it), so a Space that holds a snapshot cannot be moved to another Profile: not by "Move its Spaces" when a Profile is deleted, not by Set
// Profile in a Space's menu. `snapshots` is how many saved pages the Profile (or the Space) holds, in a pin, a kept pin, a pending imported pin or a tab of any window.
// An imported page that was never opened (a Today page, or a pin an import recorded that is not a tab yet) is in the Profile's list of imported pages only, and a move retires that list's records
// of the Space: the page would be in neither Profile. So a Space that still has one is not moved either; `imported` is how many.
bool MayMoveSpaces(size_t snapshots, size_t imported);
// Whether the delete dialog offers "Move to ..." for the Profile's Spaces: a choice is asked when the Spaces hold something (OffersSpaceChoice) and none of it is a saved page or an imported
// page never opened (MayMoveSpaces).
bool OffersToMoveSpaces(size_t space_count, bool any_space_has_content, size_t snapshots, size_t imported);
// What is said when it may not: our own words, the computer (never "Mac"). For the delete dialog and for the menu.
std::u16string SpacesCannotMoveNote(size_t snapshots, size_t imported, bool deleting_a_profile);
// What is said when a pinned page of the Space has an address that cannot be carried to another Profile (the capture stops there, and so does the check that comes before a Profile is made for it).
std::u16string UncarriablePinNote();
// The ids of the imported pages of a library (crescent.imported_library) that were never opened: a page (not a bookmark) that is not removed, was not made a pin and is not a tab of the Profile
// (`live_ids`: the identities of its tabs). `space` limits them to one Space; "" is every Space, or, when `spaces` is given, every Space in it: a page whose Space is gone (an inert page
// Delete Space kept with the import) is not one any Space lists, so it is not counted. A node that is not as an import writes it is not counted.
std::set<std::string> UnopenedImportedPages(const base::DictValue& library, std::string_view space, const std::set<std::string>& live_ids,
                                            const std::set<std::string>* spaces = nullptr);

// "What happens to its 1 Space?" / "What happens to its 3 Spaces?" (the dialog said "1 Spaces" on a real Mac, 2026-12-06).
std::u16string SpacesQuestion(size_t spaces);
// Said under that question when `pages` of the Profile's pages may have text a person typed and has not sent: it does not go with a Space that moves.
std::u16string TypedTextNote(size_t pages);
// The choices in the order the dialog lists them: "Move to “X”" for each other Profile that can take Spaces (in the order given), then "Delete them with the Profile".
std::vector<std::u16string> SpaceChoiceLabels(const std::vector<std::u16string>& other_profiles);
struct SpaceChoice {
  bool move = false;
  size_t profile = 0;  // an index into the other Profiles, when `move`
};
SpaceChoice DecodeSpaceChoice(size_t index, size_t other_profiles);

// An interrupted move of a Space (the browser quit or crashed between writing the Space into the receiving Profile and taking it from the old one): put right at the next start. Both Profiles
// hold the Space: the move is taken back (the old Profile has all of it). Only the receiving Profile does: the move was done and nothing is undone. Neither: nothing to do.
bool MoveNeedsRollBack(bool old_profile_has_it, bool receiving_profile_has_it);

// ---- A Space moved between Profiles: which pages it carries ----
// A pinned page that can be a pin (an address a pin may hold: a web page, a local file, an extension's page, chrome:// and about:) is carried; a pinned page that cannot be carried stops the
// move before anything is closed, since the Space's windows close their copies when it is taken from the old Profile. A page in Today carries when it is a web page; a New Tab page or an
// internal page in Today is left behind, as it always was (it is not content), and closes with the Space.
enum class MovePage { kCarried, kLeftBehind, kStops };
MovePage PageInAMove(bool pinned, bool is_web_page, bool is_pin_address);

// What a move copied from the old Profile: the Space's record, and for each folder and pin (and Today page) its identity with a fingerprint of EVERYTHING the destination was given of it. Looked at
// again just before the old Profile loses the Space; any difference (a folder added from another window while the receiving Profile loaded, a pin made, replaced, renamed, moved, given another
// address, snoozed or put in a split, the Space renamed) stops the move and takes it back, since the old Profile would lose what the destination was not given. The Space's record and each
// folder's are compared whole (their serialization), so a field added to them later cannot be missed.
struct MoveContent {
  std::string space;  // the Space's record as the old Profile has it, serialized whole (name, icon, theme, anything else)
  std::map<std::string, std::string> folders, pins, today;  // identity -> fingerprint (a folder: its whole record)
  std::vector<std::string> splits;                          // each split view among the moved pages: their identities in order, joined (sorted)
  bool operator==(const MoveContent&) const = default;
};
bool SourceChangedSinceCopy(const MoveContent& copied, const MoveContent& now);
// A pin or Today page as the move gives it to the destination: every field. The fingerprint is made from all of them (the .cc binds every member, so a field added here that the fingerprint
// does not take is a compile error). `title_is_pages_own`: the page is open and its title is the page's own, which changes by itself (an unread count): left out of the comparison; the title of a
// pin that is closed or kept is stored, and is compared.
struct PinRecord {
  std::string identity, address, title, folder;  // `address`: the pin's saved address (Replace Pinned URL with Current Page changes it, and nothing else)
  std::u16string name, emoji;
  bool pinned = false, favorite = false, title_is_pages_own = false;
  int64_t snooze_until_ms = 0, added_ms = 0;
  size_t position = 0;  // among the Space's pages in the order the sidebar shows them
};
std::string PinFingerprint(const PinRecord& pin);

// Whether a move that has reached the receiving Profile's window may go on: the window and the Profile's preferences are there, and the Profile's deletion has not been confirmed meanwhile (a Space
// added to it would go with it). Asked right before pages are added to the receiving Profile and again right before the old Profile loses the Space: a deletion can be confirmed during the
// asynchronous commit of the registry, the window's hand-off, or the session's write, and no check made before those covers it.
bool ReceivingProfileCanTakeIt(bool window_alive, bool prefs_alive, bool being_deleted);

// A pin the Profile keeps for the Space that no window holds (retained only) is judged by the same rule as a pinned tab: carried when its address is a pin address, stopping the move when it is
// not (the Space's removal forgets it, so it would be lost), and a Favorite is left to its Profile.
MovePage RetainedPinInAMove(bool favorite, bool is_pin_address);

// ---- A Space moved between Profiles: how long it may take ----
// A move that has not finished by the watchdog's time, counted from its start (a receiving Profile that is slow to load included), is taken back. One past its point of no return by then goes on: it
// may still wait for phone sync to save its Hub ids and, when that fails, to give them back, and for its commits. Whoever waits for a move waits longer than all of that, and is let go as soon as the
// move is over.
inline constexpr base::TimeDelta kMoveWatchdog = base::Seconds(40);
inline constexpr base::TimeDelta kMoveIdsWait = base::Seconds(14);      // each of the two waits for the Hub ids
inline constexpr base::TimeDelta kMoveCommitsWait = base::Seconds(12);  // (the old Profile's commit is tried three times, a second apart)
inline constexpr base::TimeDelta kMoveSettledWithin = kMoveWatchdog + kMoveIdsWait * 2 + kMoveCommitsWait;
inline constexpr base::TimeDelta kMoveDeleteWait = kMoveSettledWithin + base::Seconds(5);  // the delete dialog's, for each Space
inline constexpr base::TimeDelta kMoveHoldLimit = kMoveSettledWithin + base::Seconds(10);  // phone sync's hold on snapshots, should no one give it back
static_assert(kMoveSettledWithin > kMoveWatchdog + kMoveIdsWait * 2 && kMoveDeleteWait > kMoveSettledWithin && kMoveHoldLimit > kMoveSettledWithin);

// ---- A Space moved between Profiles: what is on disk at a crash ----
// A move changes three files that the browser writes on its own time, each up to ten seconds after a change: Local State (the journal), the receiving Profile's Preferences (the Space
// added) and the old Profile's (the Space removed). Nothing orders those writes, so a crash may keep any of them and lose any other. The move forces them, one at a time, in the one order
// that is safe at every crash point, and the next step waits for the commit before it:
//   1. the journal is written and committed, before anything else changes;
//   2. the receiving Profile gets the Space, and its Preferences are committed;
//   3. once its session has the pins too (below), the journal entry is marked FINAL, committed and read back. The receiving Profile has everything on disk, and this is the point of no return: from
//      here a start FINISHES the move and never takes it back (after it the receiving Profile's copy may be the only one with what the person did since);
//   4. then the Hub ids go with the Space, saved and read back, before the old Profile can be read as having lost anything;
//   5. then the old Profile loses it in one task (tabs closed, saved pins forgotten, the Space's id recorded as dead in the same write, so that a tab of it its session file still has is swept),
//      and its Preferences are committed and read back. In that same task the receiving Profile still holds the Space and is not being deleted, or the old one keeps it (kKeptInOld);
//   6. only then the journal is cleared and committed.
// A move taken back (it did not finish) undoes step 2 the same way: the receiving Profile's copy goes, is committed, and only then the journal is cleared. If the Hub ids cannot be saved the old
// Profile has not been touched: the ids go back, the mark is taken off (read back) and the move is taken back; if that cannot be saved either, the mark stays, both Profiles keep the Space, and
// the next start finishes the move. A Hub ids file that cannot be read does not hold a move: it goes on without them.
// The moved pins are tabs of the receiving Profile, kept by its session writer, which writes on a half-second timer after a change (Chromium's CommandStorageManager). A crash in that time would leave
// the receiving Profile with the Space and without its pins once the old Profile has lost both. So after the pins are in its tab strip the move makes the session write NOW and waits until the
// backend has appended it without an error (kReceivingSessionWritten), and only then does the old Profile lose the Space. Until then a crash leaves the Space in both registries, and the start
// takes the move back (the old Profile has all of it; so does one whose entry was never marked final).
// KNOWN LIMIT (written down, not fixed): the session is made to write and the write is checked for an error; it is not read back from the file, and a disk that accepts a write and loses it
// (a failure after the write call) is outside what a process can see.
// KNOWN LIMIT: a saved address changed in the old Profile in the seconds between the mark and a crash goes back to the copied one.
// KNOWN LIMIT: when the Hub ids could neither be saved nor given back and the browser then crashes, a pin added in the old Profile can show in the receiving one as well (a double, nothing lost).
// KNOWN LIMIT: a Space moved back to the old Profile after a crash and before that Profile has opened a window can show its old tabs twice (duplicates, nothing lost).
// The journal names the Space under both ids: `space` in the old Profile and `adopted` in the receiving one (which is not the old one when the receiving Profile already had that id).
struct MoveJournalEntry {
  std::string source, target;  // the two Profiles' folders in the user data directory
  std::string space;           // the Space's id in the old Profile
  std::string adopted;         // its id in the receiving Profile
  std::string binding;         // the Hub ids that go with the Space when the move is final (crescent/phone_sync_collect.h: MovedSpaceToJson), "" when there is none to move
  bool final = false;          // the receiving Profile has all of it on disk: a start finishes the move. An entry of an earlier build has no mark
  std::optional<std::vector<std::string>> copied;  // the identities of the pages (pins and Today) the move copied: only these leave with the Space. An entry of an earlier build has no list
  bool operator==(const MoveJournalEntry&) const = default;
};
// Whether an entry that was read from Local State can be acted on: plain folder names, two different Profiles, both ids named.
bool IsValidMoveJournalEntry(const MoveJournalEntry& entry);
// An entry as Local State holds it. Every field is typed: a field that is there and is not text (the Space's ids, the binding) is an error, not an absent one, and the entry is left alone (never
// acted on: an `adopted` that is not text must not be taken for the old Space's id, or a repair could take out a Space the receiving Profile had). An entry of an earlier build has no `adopted`
// and holds the Space under the one id; any other field (a list of snapshot files an earlier build wrote) is read past.
std::optional<MoveJournalEntry> ParseMoveJournalEntry(const base::Value& value);
// The entry as it is written, and the pending list's entry equal to `entry` written again with the mark set or taken off (false when the list has no such entry).
base::DictValue MoveJournalDict(const MoveJournalEntry& entry);
bool MarkMoveEntry(base::ListValue& pending, const MoveJournalEntry& entry, bool final);

// Whether Space `space` of Profile `profile` (folder names) is one of the two copies a pending journal entry names (the Local State list). Until the entry is settled neither copy is lifted
// (the Space bar's icon, a card on the Spaces page) or moved on: after a move whose old Profile could not be saved, a second move from the receiving Profile would leave the old Profile's disk and
// the third Profile each with the Space. An entry whose Profile is gone, or that can now be written, is settled at the next start.
// `space` "" is any Space of the Profile. `under_way`, when given, limits it to the entries whose move this process is still settling: neither such a Space nor its Profile is deleted meanwhile.
bool SpaceIsMoving(const base::ListValue& pending, const std::string& profile, const std::string& space, const std::function<bool(const MoveJournalEntry&)>& under_way = {});
// What the person is told when a move cannot be saved, and when another of that Space is refused until it is.
std::u16string UnsettledMoveNote();

// What the start does for an entry, from the two registries as the disk has them, by the ids each holds the Space under. Both hold it and the entry has no final mark: the move is taken back (the
// old Profile has all of it). Both hold it and the entry is final (kFinish): the Hub ids are moved, the old Profile loses it, and only when that is read back is the entry cleared. A final entry
// whose receiving Profile lacks the Space (deleted there since, or the Profile is gone) keeps the old Profile's. Otherwise the entry is only cleared. Never both removed: the receiving Profile's own Space (one with the old
// Space's id, when `adopted` is another) is never touched, because only `adopted` is removed from it.
// kComplete: the old Profile has lost the Space and the receiving one has it (the move was done and the entry not yet cleared): the Hub ids that go with the Space are moved now, the Space's id is
// recorded as dead in the old Profile (read back), and the entry is cleared. The ids are moved only when a move is final (never on a move that is taken back), and the entry carries them so that a
// crash right after cannot lose them.
enum class MoveRepair { kClear, kRollBack, kFinish, kComplete };
MoveRepair RepairOf(bool old_profile_has_space, bool receiving_profile_has_adopted, bool final = false);
// The same for a journal entry and the ids of the Spaces each Profile's registry holds on disk: the old Profile is asked for `space`, the receiving one for `adopted`.
MoveRepair RepairEntryOf(const MoveJournalEntry& entry, const std::set<std::string>& old_profile_space_ids, const std::set<std::string>& receiving_profile_space_ids);
// What a start knows of one of an entry's two Profiles when it chooses the repair.
struct MoveProfileFacts {
  bool exists = false;      // the browser has the Profile (one that is gone holds nothing)
  bool unreadable = false;  // its Preferences are there and cannot be read: it would load with defaults, and what it holds is not known
  std::set<std::string> spaces;
};
// RepairEntryOf from those; a Profile that is gone leaves nothing to do but clear the entry. nullopt: one cannot be read, so the entry is kept and looked at again at the next start.
std::optional<MoveRepair> RepairAtStart(const MoveJournalEntry& entry, const MoveProfileFacts& old_profile, const MoveProfileFacts& receiving);
// Asked in the very task in which the old Profile would lose the Space: only while the receiving one still holds it and is not being deleted.
bool OldProfileMayLoseIt(bool receiving_has_space, bool receiving_being_deleted);
// A page of a Space as a Profile has it: a tab of it, or a pin the Profile keeps.
struct MovePageSeen {
  std::string identity, address, title;
};
// The identities of the old Profile's pages that went with the Space, and so leave it: those on the entry's list. An entry of an earlier build has none: only the pages the receiving Profile has, by
// identity or, failing that, by address and title.
std::set<std::string> PagesThatWent(const std::optional<std::vector<std::string>>& copied, const std::vector<MovePageSeen>& old_pages, const std::vector<MovePageSeen>& receiving_pages);
// How the move's Hub ids ended up (crescent/phone_sync.h: NoteMovedSpace).
enum class IdsTransfer {
  kSaved,       // the ids file, read back, holds them
  kNotSaved,    // the write did not hold
  kUnreadable,  // the ids file is there and cannot be read: no start may ever read it
  kNoAnswer,    // nothing came back in time
};
// What a final move does next. An unreadable file does not hold the move: it goes on without the ids. Ids that did not save leave the old Profile untouched: they are given back and the move is taken
// back (`can_give_back`), or else, as when nothing answered, the mark stays and the next start finishes it.
enum class AfterIds { kGoOn, kGiveBack, kLeave };
AfterIds AfterIdsTransfer(IdsTransfer result, bool can_give_back);
// The id the receiving Profile's copy has, which is the one that is taken out of it (never `space`: the receiving Profile may have a Space of its own with that id).
std::string IdToTakeOut(const MoveJournalEntry& entry);

enum class MoveStep {
  kJournalWritten,      // Local State, in memory
  kJournalCommitted,    // ... and on disk
  kReceivingAdopted,    // the receiving Profile's Preferences, in memory
  kReceivingCommitted,
  kReceivingSessionWritten,  // the moved pins are in the receiving Profile's session file (it writes on a half-second timer; the move makes it write now and waits for it)
  kFinalMarked,         // the entry's final mark, in memory
  kFinalCommitted,      // ... and on disk: the point of no return
  kHubIdsMoved,         // the Hub ids are the receiving Profile's, saved and read back
  kOldRemoved,          // the old Profile's Preferences, in memory
  kOldCommitted,
  kKeptInOld,           // the receiving Profile no longer holds the Space (or is being deleted): the old one keeps it, the Hub ids go back, the entry is cleared
  kFinalUnmarked,       // the mark was not seen on disk, or the Hub ids could not be saved: the mark is taken off again, the old Profile untouched
  kFinalUnmarkCommitted,
  kReceivingUndone,     // a move taken back: the receiving Profile's copy, gone in memory
  kUndoCommitted,
  kJournalCleared,
  kClearCommitted,
};
// The steps of a move that finishes (`completed`) or is taken back after the Space reached the receiving Profile's disk, and of an interrupted move put right at the start.
std::vector<MoveStep> MoveSteps(bool completed);
std::vector<MoveStep> RepairSteps(MoveRepair what);
// Whether `next` may follow `last` (nullopt: the first step). A move that cannot go on stops at the step it is at: before the receiving Profile has anything (the entry only is cleared), or
// after (the receiving Profile's copy is taken out again).
bool MoveStepMayFollow(std::optional<MoveStep> last, MoveStep next);
// A commit's callback comes whether or not the write worked (Chromium answers after the pending I/O either way), so a step that depends on a commit reads the file back first. What the disk
// holds of the three files, read after a commit, and what each commit must have put there for the move to go on.
struct MoveDisk {
  bool journal_present = false;        // Local State has the entry
  bool receiving_has_adopted = false;  // the receiving Profile's Preferences have the Space under its adopted id
  bool old_has_space = false;          // the old Profile's Preferences have it under its old id
  bool old_marked_dead = false;        // ... and their list of dead Spaces has that id
};
bool CommitHeld(MoveStep committed, const MoveDisk& disk);
// One of the three files as it was read. A Profile made a moment ago has no Preferences file yet (Chromium writes the first one some seconds later): `missing` is that, and not a failure to read.
struct MoveFile {
  std::optional<std::string> text;  // nullopt: it was not read
  bool missing = false;             // there is no such file
};
// What the files say. nullopt when one of them says nothing (it could not be read, or is not JSON). Only the receiving Profile's may be missing: it holds no Space then.
std::optional<MoveDisk> MoveDiskFrom(const MoveJournalEntry& entry, const MoveFile& local_state, const MoveFile& receiving, const MoveFile& old_profile);
// What a move does when a commit it waited for is not on disk: before the receiving Profile has anything (journal not written) the entry only is cleared; once the receiving Profile has the Space
// in memory its copy is taken out again before the entry is cleared; a loss that cannot be undone (the old Profile's removal, or the undo itself, not on disk) leaves the entry in place so that the
// next start settles it. These are the steps the move takes from the step before the failed commit.
std::vector<MoveStep> RecoveryAfterUnheldCommit(MoveStep failed);
// A file that is there and says nothing: it could not be read, or is not JSON.
bool IsUnreadableFile(const MoveFile& file);
// From the text of a file (Local State, a Profile's Preferences): whether it has the entry in crescent.pending_space_moves, and whether the Profile's Space registry has the id.
bool LocalStateHasEntry(std::string_view local_state, const MoveJournalEntry& entry);
// Whether a file's text is a JSON object at all. A commit is verified by reading the file back, and a file that cannot be read is not one without the entry or without the Space: it is unreadable,
// and the step that waited for it does not hold.
bool IsJsonObjectText(std::string_view text);
bool PreferencesHaveSpace(std::string_view preferences, std::string_view space_id);
bool PreferencesHaveDeadSpace(std::string_view preferences, std::string_view space_id);

// The order a move's writes are checked against as they are made: Take is false for a step that is out of order (the move then stops instead of writing).
class MoveWrites {
 public:
  MoveWrites() = default;
  // The start's repair of an entry that is on disk: the journal is held from the first step, which is the undo, or the clear when there is nothing to undo.
  static MoveWrites ForRepair() {
    MoveWrites writes;
    writes.repair_ = true;
    return writes;
  }
  bool Take(MoveStep step) {
    if (!MoveStepMayFollow(last_, step)) return false;
    last_ = step;
    return true;
  }
  std::optional<MoveStep> last() const { return last_; }
  // Whether the receiving Profile has the Space (in memory) and the old one has not yet lost it: a move that is taken back now has to take the receiving Profile's copy out.
  bool ReceivingHoldsIt() const {
    return last_ && (*last_ == MoveStep::kReceivingAdopted || *last_ == MoveStep::kReceivingCommitted || *last_ == MoveStep::kReceivingSessionWritten ||
                     *last_ == MoveStep::kFinalUnmarkCommitted);
  }
  // The entry is final on disk, or may be, and the old Profile has not lost the Space: nothing but finishing the move may settle it.
  bool MarkedFinal() const {
    return last_ && (*last_ == MoveStep::kFinalMarked || *last_ == MoveStep::kFinalCommitted || *last_ == MoveStep::kHubIdsMoved || *last_ == MoveStep::kFinalUnmarked);
  }
  bool OldProfileLostIt() const { return last_ && (*last_ == MoveStep::kOldRemoved || *last_ == MoveStep::kOldCommitted); }
  // Whether the journal still has the entry, in memory (a move that wrote nothing has none to clear).
  bool JournalHeld() const {
    const bool cleared = last_ && (*last_ == MoveStep::kJournalCleared || *last_ == MoveStep::kClearCommitted);
    return !cleared && (repair_ || last_.has_value());
  }

 private:
  std::optional<MoveStep> last_;
  bool repair_ = false;
};

// The steps that end a move, from what it has written so far (`writes`): a move that stopped with the receiving Profile holding the Space takes that copy out, commits, clears its entry and
// commits; one that only holds its entry clears it and commits; one whose old Profile's loss could not be saved (`keep_journal`), or that is final and has not finished, leaves the entry for the
// next start. The move's own code runs these steps, and RecoveryAfterUnheldCommit is made from them, so what the smoke walks is what the browser does.
std::vector<MoveStep> SettleSteps(const MoveWrites& writes, bool ok, bool keep_journal);

// ---- A move taken back leaves nothing of its pins behind ----
// The moved pins are in the receiving Profile's session under the Space's new id (its timer, or the move's forced write, saved them). A move taken back removes that Space from the receiving
// Profile's registry, and a pin restored with a Space the registry does not have is shown in Home: duplicates of the pins the old Profile still has. So the same write that removes the
// Space records its id as dead (a list in the Profile's Preferences), and a tab restored with a dead Space's id is closed and forgotten by the sweep that runs whenever a window of the Profile
// appears or gains tabs (space_menu.cc: DeadSpaceWatcher). The ids are never dropped: each is one UUID, and an id dropped would let a tab of that Space come back into Home.
// The OLD Profile of a move that finishes records the id the same way, in the write that removes the Space: tabs its session file still has of it are copies of what the receiving Profile holds.
// The list after a rollback of `adopted`: the id last, once. An empty id changes nothing.
std::vector<std::string> DeadSpacesAfterRollback(std::vector<std::string> dead, const std::string& adopted);
// The list once a Space with this id is adopted again (a Space keeps its id in the Profile it moves to unless that has it): it is not dead any more, or its pins would be swept as they arrive.
std::vector<std::string> DeadSpacesAfterAdoption(std::vector<std::string> dead, const std::string& adopted);

// Where what is left in a Space that a rollback removes goes: the receiving Profile's first Space that is not the one removed (its Home), kept and not closed. "" when there is none.
std::string SpaceToRehomeInto(const std::vector<std::string>& registry_space_ids, const std::string& removed);
// The kept pins a start's take-back forgets in the receiving Profile: those of the moved pages among the ones it keeps in that Space.
std::vector<std::string> PinsToForgetOnTakeBack(const std::vector<std::string>& kept_in_space, const std::set<std::string>& moved_identities);
// Which of the moved pages are still as they were copied when the old Profile loses a Space after the point of no return: `copied` and `now` are identity -> address. One the person has taken
// elsewhere since is not, and stays in the old Profile's Home, as does anything that is new there.
std::set<std::string> StillAsCopied(const std::map<std::string, std::string>& copied, const std::map<std::string, std::string>& now);
// What a move that is taken back leaves in the Space it removes: the tabs and the kept pins it did not make. One the person made there while the move waited has another identity than the pages it carried.
// The rest, which a rollback that removes the Space keeps (re-homed to the receiving Profile's Home, never closed): the tabs and the kept pins the move did NOT add. The two lists are a partition of
// what is in the Space: what the move added is closed and forgotten (a copy of what the old Profile still has), and what is left is the person's. A move that stops in a path that knows what it moved
// (a failure, the watchdog) uses both, and so does the start's repair with the journal's list of what was copied; with an entry of an earlier build it keeps nothing and the sweep closes what is restored.
// Whether a pin the Profile keeps (by identity and Space) is re-homed when a rollback removes Space `from`: it is in that Space and the move did not add it.
bool RehomeKeptPin(const std::string& identity, const std::string& space, std::string_view from, const std::set<std::string>& moved_identities);
std::vector<size_t> TabsLeftByAMove(const std::vector<std::string>& tab_identities, const std::set<std::string>& moved_identities);
std::vector<std::string> PinsLeftByAMove(const std::vector<std::string>& kept_in_space, const std::set<std::string>& moved_identities);
bool IsDeadSpace(const std::vector<std::string>& dead, const std::string& id);
// The identities of the pins (identity, Space) a Profile keeps in a Space its registry has. A dead Space's tab with one of them closes without the Profile forgetting that pin: it is not this tab's
// (a move that did not carry it put it in Home).
std::set<std::string> PinsKeptInLivingSpaces(const std::vector<std::pair<std::string, std::string>>& pins, const std::set<std::string>& registry_ids);
// Which of a Profile's tabs a sweep closes: those whose Space id is dead and that the registry does not have again (`registry_ids`). It has no notion of time: it is asked whenever a window of the
// Profile restores or gains tabs, however long after the rollback that is.
std::vector<size_t> TabsOfDeadSpaces(const std::vector<std::string>& dead, const std::set<std::string>& registry_ids, const std::vector<std::string>& tab_spaces);
// Whether one of those is the person's and goes to Home, not closed: one that is not among what a move taken back had copied there (`copies`: dead id -> identities). A session can restore it long after
// the take-back, a pin before its saved record was written. With no list for the id every tab of it closes. A Favorite always stays: it belongs to every Space, and no move carries it.
bool DeadTabStays(const base::DictValue& copies, const std::string& space, const std::string& identity, bool favorite = false);

// What a forced session write means (the answer of SessionServiceBase::SaveNowAndReply): the backend answered and reported no write error, and nothing that was passed to it is waiting in memory
// for the encryptor (an encrypted session's append is queued until the key is ready: the backend can then answer with no error while nothing is on disk). Only then are the pins on disk.
bool SessionWriteHeld(bool backend_clean, bool append_waiting_for_encryptor);

// After a crash Chromium asks "Restore pages?" and its session service does not save until the person answers (SessionService::is_saving_enabled() is false), so a moved Space's pins cannot be made
// durable in that Profile and the move would only be taken back, silently. `profile_loaded`: the receiving Profile is loaded (one that is not has no session service to ask: it is asked again once it
// has loaded, before anything is written); `service_present` and `saving_enabled`: its session service and whether it writes. A Profile without a session service is another failure (SessionWriteHeld).
bool SessionWaitsForCrashAnswer(bool profile_loaded, bool service_present, bool saving_enabled);
// What is said instead of starting the move (or when the forced session write failed for that reason): our own words, with the name of Chromium's bubble.
std::u16string RestorePagesFirstNote();
// What a forced session write that did not hold says: the note above when the session was not saving because of the crash, nothing otherwise (the log line says why the move was taken back).
std::optional<std::u16string> NoteForFailedSessionWrite(bool written, bool waits_for_crash_answer);
// The emoji a move gave the receiving Profile (from the Space's icon) is given back when the move is taken back, but only if it is still what the move set: a person who chose another has the last word.
bool EmojiToGiveBack(std::string_view current, std::string_view set_by_move);
// Whether the emoji is given back when a move ends: only when the move did not happen. A move whose old Profile has lost the Space, or whose last write is only
// still on its way to disk (the journal stays, and the next start finishes it), keeps the Space in the receiving Profile, and its icon with it.
bool GiveEmojiBackWhenMoveEnds(bool ok, bool persist_failed, bool old_profile_lost_it, bool emoji_lent);
// Whether the move is refused before it starts because "Restore pages?" is unanswered: only when the receiving Profile has a window, which is where Chromium shows
// that bubble. A Profile with no window has no bubble to answer (opening its window can settle it), so the move goes ahead and, if its session still does
// not write, is taken back with the same note.
bool RefuseMoveForCrashAnswer(bool waits_for_crash_answer, bool receiving_has_window);

// ---- Which Profiles an absence scan may take (the owner's decision: "Profiles deleted before this ships: leave them") ----
// The host keeps, with the folders it has read (profiles.json), the ids of the Profiles it has SEEN PRESENT under this build: every Profile whose folder exists at a start, and every Profile it reads.
// A Profile that was already absent when this build first ran was deleted before it shipped, whatever its record says, and is left alone.
struct KnownProfiles {
  std::map<std::string, std::string> folders;  // Profile id -> folder, as the host last read them
  std::set<std::string> present;               // the ids seen present under this build
  bool operator==(const KnownProfiles&) const = default;
};
// The file's text: {"profiles":{id:folder},"present":[id]}. A file of an earlier build has no "present": none seen (so none is taken until this build has seen it present). Text that is not one: none.
KnownProfiles ParseKnownProfiles(std::string_view text);
std::string SerializeKnownProfiles(const KnownProfiles& known);
// Adds to `present` the ids of `folders` whose folder `is_present_now` says is a Profile of the browser's that exists; true when it changed.
bool NoteProfilesPresent(std::set<std::string>* present, const std::map<std::string, std::string>& folders, const std::function<bool(const std::string& folder)>& is_present_now);
// What a Hub made from a joined computer reads at first: the Profiles the pairing links ({folder, id}), each taken as seen present. Not the folders in `gone`, which are no Profile of this browser
// any more (deleted here, the link not let go of yet): deleting a Profile on a joined computer removes only its own copy, and a Hub that knew the folder would read its absence as the person
// deleting the Profile for every device.
KnownProfiles KnownFromLinks(const std::vector<std::pair<std::string, std::string>>& links, const std::set<std::string>& gone);

// ---- The send before the delete (step 0 of the core's note) ----

enum class BeforeDelete {
  kGoOn,        // nothing to send, or it went through (or cannot be sent: the record is unreadable and the delete will replace it)
  kTryAgain,    // it failed; try again
  kGoOnBehind,  // it keeps failing: the delete goes on all the same, and the person is told that phone sync is behind (BehindNote)
};
// `sync_running`: phone sync is on and its Hub is running (otherwise there is nothing to send). `error` is PublishResult::error of the last try ("" went through); `tries` how many sends
// have been tried so far. A send that cannot be made while the record cannot be read does not stop the delete: the delete replaces that record, as the owner decided. A send that keeps
// failing (COMMAND_REFUSED, a store error, no Hub) does not stop it either (docs/plans/profile-delete-and-snooze-integration.md, step 0): the person is told, and sending goes on as soon as the
// Hub is there.
BeforeDelete AfterSendBeforeDelete(bool sync_running, const std::string& error, int tries);
inline constexpr int kSendTries = 3;

// A send when phone sync is on and there is nothing to send FROM (no window is open, so no Profile has been read: the picker alone is open, say): it is not a send that went through. The
// step before a delete counts as a send that failed (the delete goes on and the person is told that phone sync is behind, with the two things at stake), and what a send was owed stays owed
// until a send really happened.
struct SendWithNoWindowRule {
  BeforeDelete before_delete;
  bool owed_send_stays;
};
SendWithNoWindowRule SendWithNoWindow();

// What a delete does about phone sync, from what phone sync is at that moment. `kOff`: it is turned off (no marker): nothing to send, and nothing to say. `kWait`: it is turned on and
// not running yet (starting, or the browser is still at its launch): the send has to wait for it, with a cap (kStartWaits looks, kStartWaitMs apart); then it is a send that failed.
// `kSend`: running. `kBehind`: turned on and it did not start: no send is possible, which is a send that failed (the delete goes on and the person is told).
enum class SyncView { kOff, kStarting, kOn, kError };
enum class SyncBeforeDelete { kOff, kWait, kSend, kBehind };
SyncBeforeDelete SyncStateBeforeDelete(SyncView view, bool turned_on, int waits);
inline constexpr int kStartWaits = 30;
inline constexpr int kStartWaitMs = 500;

// What the person is told when the delete went on with phone sync behind, in the note's words: what is lost then is only what the send was to carry, and that is two things.
//   (a) a Space moved to another Profile in the last minutes and not yet sent is lost with this Profile at the purge, 30 days on, unless a send that lists it under its new Profile goes
//       through before (the next good send does);
//   (b) a page the record still has as dropped while the Hub already shows it live (a send that failed on the way) is not trashed again when the Profile goes, so the Profile stays out of
//       the Trash and is never purged: the person can delete it again after a good send.
// Nothing else is at stake: the text of the Profile is forgotten in the record at the delete either way.
std::u16string BehindTitle();
std::u16string BehindNote();

// ---- The host's list of deleted Profiles ----

struct DeletedProfile {
  std::string id;      // the Profile's crescent.profile_id: its node id for the core
  std::string folder;  // the name of its folder in the user data directory, to tell it from a new Profile that reuses the folder
  // The Hub has purged it, and the stores' logs have not been truncated since (the old encrypted frames of what was purged are in them until they are): it stays on the list, marked, until
  // both stores say they have. Never unmarked or forgotten again: there is nothing of it left on the Hub.
  bool purged = false;
  // Put on the list at the person's yes, before the deletion is certain (so that no crash can leave Chromium's record of it without the host's): until it is certain it is no deleted Profile, the
  // snapshot does not cover it as gone (that would trash it on the Hub before the deletion has happened, and a call-off would have to bring it back), and a start that finds it still there drops it.
  bool waiting = false;
  bool operator==(const DeletedProfile&) const = default;
};
using DeletedList = std::vector<DeletedProfile>;

// {"v":1,"profiles":[{"id":...,"folder":...}]}. Parse: "" is an empty list (no file yet); text that is not whole, or has an id that is not a lowercase UUID or a folder that is not one plain
// name (no separator, not "." or ".."), is nullopt: the list is then left as it is and the person is told.
std::string SerializeDeletedList(const DeletedList& list);
std::optional<DeletedList> ParseDeletedList(std::string_view text);
// Adds (or updates the folder of) the Profile; true when the list changed.
bool AddDeleted(DeletedList* list, const DeletedProfile& profile);
// Takes the Profile off the list; true when it was there.
bool DropDeleted(DeletedList* list, std::string_view id);
bool IsPlainFolderName(std::string_view folder);

// The Profiles Chromium's own list of deleted ones (Local State) names that the host's list does not hold: Chromium finishes a deletion that survived a crash at the next start and has no word for
// phone sync, so this is how the host learns of one it was not told of. Matched by folder with the Profiles the host has read (`known_folders`); one it never read has no text to scrub.
DeletedList UnlistedNukedProfiles(const std::vector<std::string>& chromium_folders, const std::map<std::string, std::string>& known_folders, const DeletedList& listed);

// ---- What the person asked to delete (asked-deletions.json) ----
// The person pressed delete for a Profile: kept with the Profile's id and its folder, from the moment Chromium has scheduled the deletion until the list of deleted Profiles is on disk with it (or the deletion is
// known not to have happened), so that a crash or a kill in between still leaves the host knowing who asked. The id is the one read from that Profile itself at the press (VerifiedProfileId), never one the host
// remembers for the folder: a folder is reused by other Profiles, and a Profile is deleted from the shared library only under the id it was read to have. No certain id, or a folder this host holds: no intent.
struct AskedDeletion {
  std::string id;
  std::string folder;
  bool operator==(const AskedDeletion&) const = default;
};
// {"v":1,"deletions":[{"id","folder"}]}. Text that is not whole, and an entry with no valid id, ask for nothing.
std::string SerializeAsked(const std::vector<AskedDeletion>& asked);
std::vector<AskedDeletion> ParseAsked(std::string_view text);
// The id a Profile has from what was read of it: the loaded preference, its Preferences file, its id file ("" for what is missing or not an id). The one id every valid source agrees on; "" when none is valid or two
// say different ones (nothing then names the Profile for certain).
std::string VerifiedProfileId(const std::string& loaded, const std::string& preferences_file, const std::string& id_file);
// The entry of `asked` that says the person asked to delete exactly this Profile (id and folder).
std::optional<AskedDeletion> AskedEntryFor(const std::vector<AskedDeletion>& asked, const std::string& id, const std::string& folder);
// Whether the start can let go of an entry: the list of deleted Profiles has the Profile as a certain entry ON DISK (`acknowledged`: what was read from the file or acknowledged by a write, never what is only in
// memory), or the folder is still this very Profile and not marked for deletion (the deletion did not start or was called off), or the folder is gone and the host never read a Profile of that id (nothing of it
// was sent). False while the record could not be read, and for a Profile the host knows that is gone: the write of the list settles it.
bool AskedEntryIsSettled(const AskedDeletion& entry, bool folder_is_this_profile_now, bool folder_on_disk, bool record_readable, const std::map<std::string, std::string>& known_folders, const DeletedList& acknowledged);

// The ids of the Profiles on the list that a snapshot covers as gone: the deletions that are certain, not the ones that are only waiting, and not the ones the Hub has purged.
std::vector<std::string> CoverableDeletedIds(const DeletedList& list);

// A purge removed these Profiles from the Hub (PurgeNow's `purged`): each is marked and stays on the list. True when the list changed.
bool MarkPurged(DeletedList* list, const std::vector<std::string>& ids);
// A truncation of the stores' logs was tried: when both stores reported success every marked Profile comes off the list; when either did not (TRUNCATE_FAILED), they all stay for the next try.
// True when the list changed.
bool CleanUpPurged(DeletedList* list, bool both_stores_truncated);
bool AnyPurgedWaiting(const DeletedList& list);

// Whether the delete may start once the host's list has been written (in the write's reply, where the Profile is read again): not when the list could not be saved (nothing is changed and the person
// is told), and not when something arrived since they confirmed (the delete is called off and the waiting entry comes off).
enum class StartDelete { kYes, kListNotSaved, kSomethingArrived };
StartDelete MayStartDelete(bool list_written, bool content_unchanged);

// A Profile the record (published.json) knows whose folder is gone from the disk and from the browser's list of Profiles was deleted, whoever deleted it and in whatever order Chromium and the
// host recorded it (a policy, a picker, a crash; a temporary Profile Chromium's own cleanup removes without a word): at the start it is put on the list and forgotten, which scrubs its text from
// the record. `known_folders` is Profile id -> folder as the host last read them; `folder_is_gone` says whether a folder is no Profile of the browser's and not on the disk. A Profile the host
// never read (no folder known) is left alone: nothing says where it was.
DeletedList DeletedByAbsence(const std::set<std::string>& record_profile_ids, const std::map<std::string, std::string>& known_folders, const std::set<std::string>& seen_present,
                             const DeletedList& listed, const std::function<bool(const std::string& folder)>& folder_is_gone);

// What a start does about the host's list of deleted Profiles, from what is loaded: the list itself is settled whenever it is loaded, whether phone sync is on or not (a deleted Profile's text
// is scrubbed in the record all the same); what Chromium's list and the record say needs the folders the host has read, and waits for them (loading them when phone sync is off, which does not
// load them by itself).
struct ReconcileStart {
  bool settle_list = false;     // unmark what still exists, forget what is gone
  bool cover_lost = false;      // Chromium's list and the record's Profiles with no folder
  bool load_folders = false;    // read profiles.json (phone sync does not, when it is off)
  bool try_again = false;       // what is left waits for the folders
};
ReconcileStart WhatAStartDoes(bool list_loaded, bool folders_loaded, bool folders_loading);

// A purge's writes, in the order that cannot lose a truncation: the marker that says the stores' logs are owed a truncation is written BEFORE the purge's record is (the record is what tells
// the core the Profile is purged, and nothing then reports it again), and cleared only when both stores have truncated.
enum class PurgeStep { kMarkerWritten, kRecordWritten, kLogsTruncated, kMarkerCleared };
std::vector<PurgeStep> PurgeWrites();
// Whether a look at the stores' logs is made now: when a purged Profile waits for it, when this purge removed one, and once at every start whatever the list says (a crash can lose the marker
// with the list; a checkpoint-truncate of stores with nothing to truncate costs nothing). `after_failure_wait` is whether the wait after a failure has passed.
bool TruncateLogsNow(bool first_look_since_start, bool purged_waiting, bool purged_now, bool after_failure_wait);

// What a Profile on the list is, now.
enum class Existence {
  kGone,        // its folder is no Profile of the browser's (or is another Profile's): its deletion happened
  kStillThere,  // it exists: its deletion did not happen (a crash or a cancel after the id was added)
  kUnknown,     // the folder is a Profile whose id cannot be read: not decided, looked at again
};
// Whether the Hub's own list of the Profiles it has read (profiles.json: id -> folder) links the listed id to the listed folder. Folders are named "Profile N" in order on each computer, so a folder
// kept apart on a promoted Mac often has the name of a deleted Profile's folder: it is not that Profile, whatever id it holds. Only a link the Hub itself recorded (or its own crash, where the deletion did
// not complete) makes the folder the deleted Profile.
enum class FolderLink {
  kNotRead,   // profiles.json is not read yet: nothing is decided
  kLinked,    // profiles.json says this id lives in this folder
  kUnlinked,  // it does not (another id, or none): a kept-apart or later folder of the same name
};
// `folder_is_a_profile`: the folder is a Profile of the browser's that is not marked for deletion; `its_id`: the id that Profile holds (nullopt: it cannot be read); `link`: see FolderLink.
Existence ExistenceOf(const DeletedProfile& listed, bool folder_is_a_profile, const std::optional<std::string>& its_id, FolderLink link);
// The link for `listed` in the Hub's id -> folder map.
FolderLink LinkOf(const DeletedProfile& listed, bool folders_read, const std::map<std::string, std::string>& id_to_folder);

// What a start does with the list: the ones to drop and unmark (they still exist), the ones to forget (they are gone), the ones left for later.
struct ReconcilePlan {
  std::vector<DeletedProfile> unmark, forget, later;
};
ReconcilePlan PlanReconcile(const DeletedList& list, const std::function<Existence(const DeletedProfile&)>& existence);

}  // namespace crescent

#endif  // CRESCENT_PROFILE_DELETE_POLICY_H_
