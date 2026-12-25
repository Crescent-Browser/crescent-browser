// Copyright 2026 Crescent Authors. MIT License.
// live-folders.toml (v0.2 step 3, PR 3.8): Live Folders that a person's own program fills. The portable half: reading the `[live.<id>]` tables, reading what the program
// prints, what an answer does to a folder, and the words the folder says when a run fails. The browser half (chromium/crescent/live_folders.cc,
// live_folder_file_entries.cc, folder_views.cc) starts the program, keeps the folder and draws it. Design: docs/plans/v0.2/files-and-rules.md, (d) Live Folders from a script.
//
//   [live.review]
//   name = "Review"                    # the folder's name when Crescent makes it
//   space = "Work"                     # a Space's name in the Profile
//   profile = "Personal"               # optional: only this Profile (its name as Profiles shows it); without it, every Profile that has the Space
//   run = ["scripts/prs-to-review"]    # the program and its arguments: no shell, no placeholders in the arguments
//   every = "10m"                      # 5m to 24h; default 30m
//   max_items = 25                     # 1 to 50; default 25
//   secrets = ["API_TOKEN"]            # optional: the program gets CRESCENT_SECRET_API_TOKEN (secrets.h)
//
// The id is the table's name ([a-z0-9][a-z0-9_-]{0,47}, entry_id.h). `name`, `space` and `run` are needed. A table that is wrong in any way (a key that does not exist, a
// value of the wrong type, a name that is empty, a program that is not named in full, an `every` out of range) is ignored on its own, with one warning
// ("live.review: every must be from 5m to 24h"; the status line and Settings put "live-folders.toml: " in front), and every other table still applies. The file as a whole never
// fails. At most kMaxLiveFolders tables are read. local/live-folders.toml is laid over the shared file by id (OverlayEntries, "live": a local table replaces the shared one with
// the same id as a whole).
//
// The program prints JSON, at most 256 KiB, in either shape (ReadLiveItems):
//
//   [ { "title": "Fix the login page", "url": "https://github.com/acme/app/pull/812" }, ... ]
//   { "items": [ { "title": "...", "url": "..." }, ... ] }
//
// `url` is needed: http or https, at most 2,048 bytes, no user name or password, no space or control character. `title` is optional (the browser then shows the site's name):
// a title that is not text is ignored, line breaks become spaces, and it is cut at 300 bytes. Other keys are ignored. An item of another shape is dropped and counted. The first
// item with an address wins. An empty list is an answer: the folder empties. Anything that is not one of the two shapes is not an answer (a failure): the folder keeps its items.
// What the program printed is read with the JSONC reader, so a comment or a trailing comma does no harm.
//
// Pure, C++20, standard library only, no exceptions, no file I/O.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/commands_map.h"
#include "native/core/config/entry_id.h"
#include "native/core/config/program_status.h"
#include "native/core/config/toml.h"

namespace crescent::config {

// The file this reads (loader.h's kKnownFiles has it too).
inline constexpr char kLiveFoldersFileName[] = "live-folders.toml";
// The same file for this computer only, laid over it by id (CombineLiveFolderFiles).
inline constexpr char kLocalLiveFoldersFileName[] = "local/live-folders.toml";

inline constexpr size_t kMaxLiveFolders = 50;
inline constexpr size_t kMaxLiveFoldersWarnings = 20;
inline constexpr size_t kMaxLiveFolderNameBytes = 200;
inline constexpr size_t kMaxLiveSpaceNameBytes = 768;  // as `space` in commands.jsonc
inline constexpr int64_t kMinLiveEverySeconds = 5 * 60;
inline constexpr int64_t kMaxLiveEverySeconds = 24 * 60 * 60;
inline constexpr int64_t kDefaultLiveEverySeconds = 30 * 60;
inline constexpr size_t kMinLiveItems = 1;
inline constexpr size_t kMaxLiveItems = 50;
inline constexpr size_t kDefaultLiveItems = 25;
inline constexpr size_t kMaxLiveItemUrlBytes = 2048;
inline constexpr size_t kMaxLiveItemTitleBytes = 300;
// What a program may print (ProgramLimits::keep_bytes of a Live Folder; more is a failure of the run, never read).
inline constexpr size_t kMaxLiveOutputBytes = 256 * 1024;
inline constexpr char kLiveEntryKeys[] = "name, space, profile, run, every, max_items and secrets";

// One `[live.<id>]` table that reads cleanly.
struct LiveFolderEntry {
  std::string id;
  std::string name;     // the folder's name when Crescent makes it, trimmed
  std::string space;    // a Space's name, trimmed, as written
  std::string profile;  // a Profile's name, trimmed, as written; empty: every Profile
  std::vector<std::string> argv;  // the program and its arguments, as written; argv[0] is scripts/<name>, ~/..., a place or a full path
  int64_t every_seconds = kDefaultLiveEverySeconds;
  size_t max_items = kDefaultLiveItems;
  std::vector<std::string> secrets;  // the names its program is given (secrets.h)
  bool local_only = false;  // the program is a full path: it works on this computer only
  bool inert = false;       // the program is {path:name} and this computer has no such place: the entry waits (it is not a mistake)
  std::string inert_code;   // kInertNoPath when inert, else empty
  std::string status;       // for an inert entry: "choose a folder for `finance` on this computer"
  std::string place;        // for a program written with a {path:name} this computer has: its full path, which is what is started; else empty
  std::string file = kLiveFoldersFileName;  // the file that declares it: this one, or kLocalLiveFoldersFileName
  bool operator==(const LiveFolderEntry&) const = default;
};

struct LiveFoldersResolved {
  std::vector<LiveFolderEntry> entries;  // the tables that read cleanly, in the file's order, at most kMaxLiveFolders
  std::vector<std::string> warnings;     // one line per problem, in the order the file is read, at most kMaxLiveFoldersWarnings
  size_t more_warnings = 0;              // how many more problems there were than are listed
  const LiveFolderEntry* Find(std::string_view id) const;
  bool operator==(const LiveFoldersResolved&) const = default;
};

// Reads the merged live-folders.toml (the shipped default overlaid by the person's file). Never
// fails. `context` is the one commands.jsonc reads its programs with: without it a {path:name} is inert with no warning, and with `check_places` it is a warning too.
LiveFoldersResolved ResolveLiveFolders(const Value& merged, const CommandContext* context = nullptr);

// live-folders.toml and local/live-folders.toml read together, by the one rule the browser and `crescent config check` share. `resolved` is the shared file with the local
// one laid over it by id (OverlayEntries: a local table replaces the shared one as a whole, and comes after the shared ones that stay); each entry says which file
// declares it, which is what the owner check of its program looks at. Each file says what is wrong with its own tables, also a shared table that is replaced (another
// computer reads it). The limit of kMaxLiveFolders is judged on the two together, and a table past it is said by the file that writes it.
struct LiveFoldersFileWarnings {
  std::vector<std::string> warnings;  // at most kMaxLiveFoldersWarnings
  size_t more_warnings = 0;
};
struct CombinedLiveFolders {
  LiveFoldersResolved resolved;
  LiveFoldersFileWarnings shared;
  LiveFoldersFileWarnings local;
};
CombinedLiveFolders CombineLiveFolderFiles(const Value& shared, const Value& local, const CommandContext* context = nullptr);

// ---- What a program prints ----

struct LiveItem {
  std::string url;    // trimmed, http or https, as written
  std::string title;  // cleaned and cut; empty when the program gave none
  bool operator==(const LiveItem&) const = default;
};

// The items of `root` (a parsed answer, JSONC with a list allowed at the top): the first `max_items` that are good, in the program's order. A top level that is a list, or an
// object whose `items` is a list, is the shape; none for anything else (not an answer: a failure). An empty list is an empty vector (an empty folder). A bad item (not an object, no
// text `url`, an address that is not allowed) is dropped and counted in `*skipped` (when given); so is an item whose address an earlier one has not: those are not bad, and are not counted.
std::optional<std::vector<LiveItem>> ReadLiveItems(const Value& root, size_t max_items, size_t* skipped = nullptr);

// Whether `url` is an address a Live Folder item may have, and the address as it is kept (the text trimmed). The same rule ReadLiveItems applies.
bool IsLiveItemUrl(std::string_view url, std::string* kept = nullptr);

// A program's whole output: parsed (at most kMaxLiveOutputBytes) and read. !ok is a failure and says why in `problem`: "printed text that is not JSON (line 1, column 5: ...)" or
// "printed JSON that is not a list of items".
struct LiveOutput {
  bool ok = false;
  std::vector<LiveItem> items;
  size_t skipped = 0;
  std::string problem;
};
LiveOutput ReadLiveOutput(std::string_view text, size_t max_items);

// ---- Time ----

// How long after a failure the folder tries again, in seconds: the first three failures in a row wait 5, 10 and 20 minutes, the fourth and later wait `every_seconds`; none
// waits longer than `every_seconds`. `failures_before` is how many failures in a row came before this one (0 for the first).
int64_t LiveRetrySeconds(int failures_before, int64_t every_seconds);

// ---- The failure mark ----

// A folder's header shows a small warning mark after the first failure of a folder that never loaded, or the third failure in a row. It goes with the next success.
bool ShowsLiveFailureMark(bool ever_loaded, int failures_in_a_row);

struct LiveFailure {
  std::string folder;   // the folder's name as it is shown
  std::string program;  // argv[0] as written; empty when no program was named
  std::string what;     // how it went wrong: "exited with 1", "timed out", "printed more than 256 KiB", or the sentence of LiveOutput::problem, or why it never started
  bool started = true;  // false: the program never started, and `what` is the reason ("Turn on Run my programs in Settings > Advanced")
  std::string at;       // when, as a person reads a time: "10:42"
  std::string updated;  // when the folder last took an answer, the same way; empty when it never has
};
// "Review: scripts/prs-to-review exited with 1 at 10:42. Last updated 09:10." The first sentence has "<program> <what> at <time>" for a run and "<what>" for a program that was
// never started; the second is left out for a folder that never loaded.
std::string LiveFailureText(const LiveFailure& failure);

// ---- What an answer does to a folder ----

// An item a folder holds, as its record keeps it (live_items): the identity of the pin that stands for it, its address and its title.
struct LiveStoredItem {
  std::string identity;
  std::string url;
  std::string title;
  bool operator==(const LiveStoredItem&) const = default;
};

struct LivePlan {
  // What the folder holds after this answer, in the program's order: the items already stored that are still listed (with the program's latest title) and the new ones. A
  // stored item that the person holds elsewhere is one of them too, so that its identity is not forgotten (see `held`).
  std::vector<LiveStoredItem> items;
  // The new ones: they become unloaded pins in every window. An item the person closed is still stored, so it is never here again.
  std::vector<LiveStoredItem> added;
  // The stored items that are not listed any more, by identity: they close in every window.
  std::vector<std::string> removed;
  // The stored items that are still listed with another title than the one stored: an item that is not open takes it.
  std::vector<LiveStoredItem> retitled;
  // How many new addresses were left out because the person has them already: in a pin of their own in the folder, or in a tab or pin elsewhere.
  size_t own = 0;
  // The identities of the listed addresses that the person holds elsewhere (`held`): nothing of theirs is closed or retitled for them. A new one is not stored; a stored
  // one stays in `items` and the caller puts it on the closed list (LiveClosedAfter).
  std::vector<std::string> held;
  bool operator==(const LivePlan&) const = default;
};

// `stored` is what the record held, `answer` the program's items with their addresses and titles already in the form the browser shows (address as the browser writes it,
// the site's name for a missing title), `own_urls` the addresses of the person's own pins in the folder (pins that are not one of `stored`). A stored item keeps its identity
// whatever the folder's id is now; a new one takes `identity_for(url)`. In one answer the first item with an address wins, and so does the first with an identity.
// `held` are the identities of the tabs and pins of the person's that are not pinned items of this folder: an address with one of them, stored or new, is never added or
// retitled, and is not in `removed`. A stored one is checked and kept under its stored identity.
LivePlan PlanLiveAnswer(const std::vector<LiveStoredItem>& stored, const std::vector<LiveItem>& answer, const std::set<std::string>& own_urls,
                        const std::function<std::string(const std::string& url)>& identity_for, const std::set<std::string>& held = {});

// ---- When a folder runs ----

// When one folder's program or feed is run next. Times are milliseconds on a clock that only goes forward. Both the next run and a retry are counted from when the run
// before them started, so that how long a run takes never pushes the next one back.
struct LiveSchedule {
  bool running = false;
  std::optional<int64_t> from_ms;     // the next run is counted from this; none: due now
  std::optional<int64_t> wait_ms;     // after a failure: how long after `from_ms` the next try is (never longer than `every`); none: `every`
  std::optional<int64_t> started_ms;  // when the run that is going (or the last one) started
  std::optional<int64_t> before_ms;   // `from_ms` as it was before that run, for a run that is abandoned
  int failures = 0;                   // failures in a row
  std::string input;                  // what the folder was last run with (LiveRunInput); empty for a feed
};
// True when the folder is due (not running, and `force`, or due now, or `every` has passed): it is then marked running.
bool BeginLiveSchedule(LiveSchedule& schedule, bool force, int64_t now_ms, int64_t every_ms);
// A run ended. ok: the failures are forgotten and the next run is `every` after this one started. Not ok: the next try is LiveRetrySeconds after this one started.
void EndLiveSchedule(LiveSchedule& schedule, bool ok, int64_t now_ms, int64_t every_ms);
// A run that nothing is recorded for (its windows are gone, or it was never made): the folder is due as it was before the run.
void AbandonLiveSchedule(LiveSchedule& schedule);
// The folder is due at once, also after a run that is going is abandoned.
void MakeLiveScheduleDue(LiveSchedule& schedule);
// `input` is what the folder's entry would run now. When it is not what the folder was last run with, the folder is due at once and the earlier failures are forgotten.
// True when it changed. The first input of a folder is not a change.
bool SetLiveScheduleInput(LiveSchedule& schedule, std::string input);
// Everything of an entry that changes what is run or where its answer goes: the program and its arguments, the Space, the Profile, how many items are kept, and whether it
// waits for a place of this computer or where that place is. The name and `every` are not in it.
std::string LiveRunInput(const LiveFolderEntry& entry);
// The program and its arguments as the runner is given them: argv, with the program's place on this computer in it. The runner knows no name of local/paths.toml.
std::vector<std::string> LiveRunArguments(const LiveFolderEntry& entry);

// Whether a result of the runner is of a run that was never made: cancelled, refused because Run my programs is off, programs do not run on this system or too many
// refreshes wait, or dropped because the browser quits. Nothing is recorded for it, and it is not a failure. `skipped` is the runner's sentence, empty for a run that started.
bool LiveRunWasNotMade(std::string_view skipped, bool cancelled);

// ---- What the person closed ----

// The closed list after an answer: what was closed before, and every stored item the person holds elsewhere (they moved it out of the folder, made it a Favorite or
// unpinned it), which stays closed after they remove their own copy. Only the identities in `plan.items` are kept.
std::vector<std::string> LiveClosedAfter(std::vector<std::string> closed, const LivePlan& plan);
// The closed identities that are still listed: an entry is forgotten once the program's answer (or the feed) no longer lists it. In `closed`'s order.
std::vector<std::string> KeepListedClosed(const std::vector<std::string>& closed, const std::vector<LiveStoredItem>& listed);
// The stored items a window may be given: not the ones the person closed.
std::vector<LiveStoredItem> LiveItemsNotClosed(const std::vector<LiveStoredItem>& stored, const std::vector<std::string>& closed);

// ---- config-status.json ----

// Why an entry whose folder the person deleted has no folder, and how it comes back.
inline constexpr char kLiveDismissedReason[] = "dismissed; the Space menu's Live Folders submenu brings it back";
// The entries of the file as `programs` lists them (program_status.h), with why one does not run: it waits for a place of this computer, else `refusal`
// (ProgramStartRefusal: Run my programs is off, or programs do not run on this system). `resolved` holds the program's full path by entry id, where it is known.
std::vector<ProgramEntry> LiveProgramEntries(const LiveFoldersResolved& file, const std::string& refusal, const std::map<std::string, std::string>& resolved);

}  // namespace crescent::config
