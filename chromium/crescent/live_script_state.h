// Copyright 2026 Crescent Authors. MIT License.
// Live Folders that a program fills (live-folders.toml, v0.2 step 3 PR 3.8): everything that decides what a folder holds and says, as plain functions of the Profile's own
// values (the sidebar folders, the Spaces, the dismissed list, the result of a run), so that live_script_smoke can run all of it with no window and no program. When a program is
// started and what its answer does to the windows is live_folder_engine.h, which calls these.
//
// The reading of the file, of what a program prints, the retry times, the mark rule and the failure sentence are in native/core/config/live_folders_map.h; this adds the
// browser's side of them.
#ifndef CRESCENT_LIVE_SCRIPT_STATE_H_
#define CRESCENT_LIVE_SCRIPT_STATE_H_

#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "base/time/time.h"
#include "base/values.h"
#include "crescent/live_folders.h"
#include "crescent/script_runner.h"
#include <native/core/config/live_folders_map.h>

class PrefService;

namespace crescent {

// ---- The folders the file's entries make ----

// The folder records that a program fills: the id of the [live.<id>] table a record names, or none for a record that is not one.
const std::string* LiveScriptIdOf(const base::DictValue& record);
// The id of the first folder record of the entry `entry_id` ("" when there is none).
std::string FolderOfLiveScript(const base::DictValue& folders, std::string_view entry_id);
// The entry ids of the script folders among the folders whose ids are `folder_ids` (a folder that is about to be deleted, with the folders inside it), in the list's order.
std::vector<std::string> LiveScriptIdsOfFolders(const base::DictValue& folders, const std::set<std::string>& folder_ids);

inline constexpr size_t kMaxDismissedLiveScripts = 200;
bool IsLiveScriptDismissed(const base::ListValue& dismissed, std::string_view entry_id);
// `entry_id` goes on the list once (the newest are kept when the list is full). True when the list changed.
bool DismissLiveScript(base::ListValue& dismissed, std::string_view entry_id);
// `entry_id` comes off the list. True when the list changed.
bool UndismissLiveScript(base::ListValue& dismissed, std::string_view entry_id);
// The entry ids of the script folders in the Space `space_id`, for a Space that is about to be deleted.
std::vector<std::string> LiveScriptIdsOfSpace(const base::DictValue& folders, std::string_view space_id);
// Puts `entry_ids` on the Profile's dismissed list: their folders were deleted by the person, so the file does not make them again. Every path that deletes a folder or a
// Space calls it.
void DismissLiveScripts(PrefService* prefs, const std::vector<std::string>& entry_ids);

struct LiveFoldersEnsured {
  std::vector<std::string> made;                // entry ids whose folder was made now, in the file's order
  std::map<std::string, std::string> problems;  // entry id -> why it has no folder or does not run: "live.review: no Space named Work in this Profile"
};
// The id of the Space of `registry` that a folder of an entry with `space = "<name>"` is made in: the first real Space whose name matches, as links.toml's do (a Space still
// being made does not count). "" when there is none.
std::string LiveSpaceIdOf(const base::DictValue& registry, std::string_view space_name);
// Whether the Space `space_id`'s menu offers `entry` under Live Folders: it is for the Profile, does not wait for a place of this computer, has no folder, and this is the Space
// its folder would be made in.
bool OffersLiveEntry(const config::LiveFolderEntry& entry, std::string_view profile_name, const base::DictValue& registry, const base::DictValue& folders,
                     std::string_view space_id);
// Makes, in `folders`, the folder of each of `entries` that is for the Profile named `profile_name` (an entry with a `profile` names one; without, every Profile), has no
// folder yet, is not on `dismissed`, and whose Space is in `registry` (its name matches as links.toml's do; a Space still being made does not count): at the top level of
// that Space, named as the entry says, open, with `live_script` = the entry's id and no items yet. At most one folder is made for an id, here or ever: an entry that has a
// folder, or whose id is dismissed, is left alone. An entry whose Space is not in the Profile makes nothing and is told in `problems`; so is an entry that waits for a place
// of this computer. Returns what it did; `*changed` is whether `folders` is different (the caller saves it).
LiveFoldersEnsured EnsureLiveScriptFolders(const std::vector<config::LiveFolderEntry>& entries, std::string_view profile_name, const base::ListValue& dismissed,
                                           const base::DictValue& registry, base::DictValue& folders, bool* changed);
// Whether the entry is for the Profile named `profile_name`.
bool LiveEntryIsForProfile(const config::LiveFolderEntry& entry, std::string_view profile_name);

// ---- What an answer does to a folder ----

// The items a folder record holds (kLiveItemsKey) with an address, as the plan reads them. The identity of an item that has none (early builds) is its own text.
std::vector<config::LiveStoredItem> LiveStoredItemsOf(const base::DictValue& record);

// The program's items as the folder shows them: the title the program gave, cut at 300 bytes, or the site's name when it gave none. An address the browser cannot read as a
// page address is left out (the program's reading and the browser's must not disagree on one).
std::vector<config::LiveItem> LiveItemsToShow(const std::vector<config::LiveItem>& items);

// The identities of the folder's live rows, in the program's order: the stored items that are not on the closed list. None for a folder that a program does not fill (a
// feed folder's items are drawn as pins, as before).
std::vector<std::string> LiveRowsOf(const base::DictValue& record);
std::vector<std::string> LiveRowsOfFolder(const base::DictValue& folders, std::string_view folder_id);

// The identities the person closed in the folder of `record` (kLiveClosedKey).
std::vector<std::string> LiveClosedOf(const base::DictValue& record);
// The person closed (or unpinned) the pin `identity`: the live folders that hold it as an item keep it closed. True when `folders` changed.
bool CloseLiveItem(base::DictValue& folders, const std::string& identity);

struct LiveApplied {
  config::LivePlan plan;
  std::string space_id;             // the folder's Space
  std::vector<std::string> closed;  // what the person had closed before this answer: their tabs are theirs, not the fill's to close
};
// Takes `items` (as LiveItemsToShow gives them) into the record of `folder_id` in `folders`: the folder's items become the answer's, `live_updated` becomes `now`. Items the
// folder held keep their identity, a new one has `identity_for(url)`, a new one whose address is in `own_urls` (a pin of the person's own in this folder) is not added. The
// person's own pins are not touched, and an item the person closed is still stored, so it does not come back; what the answer no longer lists is forgotten from the closed
// ones too. An address whose identity is in `held` (a tab or pin of the person's that is not a pinned item of this folder) is the person's: a new one is not stored
// (LivePlan::held), a stored one stays stored and is closed from now on (config::LiveClosedAfter), so it is not added again after the person removes their copy. None when
// there is no such folder. Does not look at the Spaces: the caller saves `folders` after checking it (IsValidSidebarFolders).
std::optional<LiveApplied> ApplyLiveItems(base::DictValue& folders, std::string_view folder_id, const std::vector<config::LiveItem>& items, const std::set<std::string>& own_urls,
                                          base::Time now, const std::function<std::string(const std::string& url)>& identity_for, const std::set<std::string>& held = {});

// ---- Runs ----

// A run's result read as the answer it gives: items, or why it is not one.
struct LiveRunAnswer {
  bool ok = false;
  config::LiveOutput output;  // set when ok
  bool started = true;        // false: the program never started, and `what` is why (the runner's sentence)
  std::string what;           // when !ok: "exited with 1", "timed out", "printed more than 256 KiB", "printed JSON that is not a list of items" ..., or why it never started
};
// `result` is what ScriptRunner gave back for the entry's program. A run that was cancelled or never started, one that did not end well, one that printed too much and one
// that printed what is not an answer are failures; an empty list is an answer.
LiveRunAnswer ReadLiveRun(const ScriptResult& result, size_t max_items);

// How a time is shown to the person: "10:42" (the date too when it is not today: "Dec 3, 2026 09:10"). Tests give their own.
using LiveClock = std::function<std::string(base::Time)>;
std::string LiveClockText(base::Time time);

// What the browser knows about a folder's runs, by folder id (process-wide: every window of a Profile serves the same folder). Folders of feeds use it too, for the retry times.
struct LiveRunState {
  config::LiveSchedule schedule;  // when it runs next, and how many failures in a row there were (live_folders_map.h)
  std::string failure;            // the words of the last failure (config::LiveFailureText), while schedule.failures > 0
  base::Time ran;        // when the last run ended
  base::Time ok;         // when the last run that gave an answer ended
  int items = 0;         // the answer's items, after the folder's limit
  int skipped = 0;       // the items of the answer that were left out
};
LiveRunState& LiveRunStateOf(const std::string& folder_id);
const LiveRunState* FindLiveRunState(const std::string& folder_id);
void ResetLiveRunStatesForTesting();

// Whether the folder is due: not running, and (`force`, or due at once, or `every` has passed since the last run started). When it is, the folder is marked running.
bool BeginLiveRun(const std::string& folder_id, bool force, base::TimeTicks now, base::TimeDelta every);
// A run ended. ok: the failures are forgotten. Not ok: they count one more, the next try is LiveRetrySeconds after the run started (5, 10 and 20 minutes, then `every`,
// never longer), and `failure` is the folder's tooltip while it lasts.
void EndLiveRun(const std::string& folder_id, bool ok, base::TimeTicks now, base::TimeDelta every, base::Time at, const std::string& failure);
// A run that nothing is recorded for (the Profile has no window left, or it was never made): the folder is due as it was before the run.
void AbandonLiveRun(const std::string& folder_id);
// The folder is due at once (Run my programs was turned on).
void MakeLiveRunDue(const std::string& folder_id);
// What the folder's entry would run now (config::LiveRunInput). A change makes the folder due at once and forgets the earlier failure. True when it changed.
bool SetLiveRunInput(const std::string& folder_id, const std::string& input);

// What a run that has ended came to for its folder: the run is ended in the folder's state (EndLiveRun), and for an answer the items it gives are told as the folder shows them.
struct LiveTaken {
  bool ok = false;
  std::string words;                    // not ok: the failure's sentence (LiveFailureSentence), which is also the folder's tooltip while its mark shows
  std::vector<config::LiveItem> shown;  // ok: LiveItemsToShow of the answer's items, to go into the folder (ApplyLiveItems)
};
// `result` is what the runner gave back for the program `program` (argv[0] as written) of the folder `folder_id`, named `folder_name`, which last took an answer at `updated` (null:
// never). A failure ends the run as one (the folder keeps its items, the next try is after the retry time) and an answer ends it as a success, with its item counts in the state.
// `ticks` and `at` are now; `clock` writes a time for the person to read.
LiveTaken TakeLiveRun(const std::string& folder_id, const std::string& folder_name, base::Time updated, const std::string& program, size_t max_items, base::TimeDelta every,
                      base::TimeTicks ticks, base::Time at, const ScriptResult& result, const LiveClock& clock);

// The sentence a failure of `answer` is told in: "Review: scripts/prs-to-review exited with 1 at 10:42. Last updated 09:10." `folder_name` is the folder as the person sees it,
// `program` argv[0] as written, `updated` when the folder last took an answer (null: never).
std::string LiveFailureSentence(const LiveRunAnswer& answer, const std::string& folder_name, const std::string& program, base::Time at, base::Time updated, const LiveClock& clock);

// What the header shows: the mark rule applied to a record and the runs known about it. `record` is the folder's record.
struct LiveNotice {
  bool mark = false;
  std::string tooltip;  // the failure's words while there is a mark; else why the folder does not update, else empty
};
// `entry` is the file's entry for the record's `live_script` (null: the entry is gone). `refusal` is why no program can start now (config::ProgramStartRefusal; empty when
// they can). A folder of a feed has no mark and no tooltip here.
LiveNotice NoticeOfLiveFolder(const base::DictValue& record, const config::LiveFolderEntry* entry, std::string_view profile_name, const LiveRunState* state,
                              std::string_view refusal = std::string_view());
// "Not updating: live-folders.toml has no [live.review]".
std::string LiveNotUpdatingText(const base::DictValue& record, const config::LiveFolderEntry* entry, std::string_view profile_name,
                                std::string_view refusal = std::string_view());

}  // namespace crescent

#endif  // CRESCENT_LIVE_SCRIPT_STATE_H_
