// Copyright 2026 Crescent Authors. MIT License.
// Opt-in theme sync (issue #281, item 4): the records a theme folder travels as (SPEC 6.11), which commands a joined computer may send for them, and the plan
// that brings one computer's theme folders and the vault's records together. Pure: no file I/O, no clock. The host reads the folders and says what it knows about
// them, makes the changes the plan asks for, and keeps the base between runs.
//
// What does not know what a theme is lives in record_sync.h (docs/plans/v0.2/sync-phase-1.md section 6): the records, the plan, the base. This file is the theme kind of it: its
// limits and ids (ThemeRecordKind), what a payload holds, and every name below as a thin call into that code.
//
// A theme is at most colors.toml, crescent.toml and the presence of light.mode. Its payload is their canonical JSON; in the `settings` collection it is the head
// `theme.<id>` and the base64 of the payload in `theme.<id>:<i>`. A deletion is a head that says so: a record that is missing never deletes anything.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/sync/crescent_sync.h"
#include "native/core/sync/crypto.h"
#include "native/core/sync/json.h"
#include "native/core/sync/model.h"
#include "native/core/sync/record_sync.h"
#include "native/core/sync/replica.h"

namespace crescent::sync {

inline constexpr char kThemeKeyPrefix[] = "theme.";
inline constexpr int64_t kThemeRecordVersion = 1;
inline constexpr size_t kMaxThemePayloadBytes = 24 * 1024;
inline constexpr size_t kThemePartChars = 4000;
inline constexpr size_t kMaxThemeParts = 9;
inline constexpr size_t kMaxSyncedThemes = 64;            // live records in the vault
inline constexpr size_t kMaxSyncedThemeBytes = 1024 * 1024;  // their payloads together
inline constexpr size_t kMaxThemeFolders = 64;            // theme folders on one computer: nothing is downloaded past this
// For the host: a folder is sent only after this long without a change, and counts as removed only after this long gone. Until then it passes it as `held`.
inline constexpr int64_t kThemeQuietMillis = 10 * 1000;

// ---- A theme's content and its records ----

struct ThemeContent {
  std::optional<std::string> colors;  // the text of colors.toml
  std::optional<std::string> toml;    // the text of crescent.toml
  bool light = false;                 // there is a light.mode
  bool operator==(const ThemeContent&) const = default;
};

// A theme folder's name that may travel: a theme id that is not reserved (not a theme that comes with Crescent, not Follow Omarchy).
bool SyncableThemeId(std::string_view id);

// Why this content cannot travel, or empty when it can: "NO_FILES" (neither colors.toml nor crescent.toml), "NOT_TEXT" (not UTF-8, or a NUL byte), "TOO_LARGE",
// "BAD_TOML" (crescent.toml does not parse), "BAD_PALETTE" (colors.toml does not parse). The same check is made before sending and on what is received.
std::string ThemeContentProblem(const ThemeContent& content);
// The canonical JSON of the content, and the hex SHA-256 of it. ThemeHash is empty for content that is not text.
std::string ThemePayload(const ThemeContent& content);
std::string ThemeHash(const Crypto& crypto, const ThemeContent& content);

using ThemeKey = RecordKey;  // {id, part}; part -1 is the head
// "theme.<id>" or "theme.<id>:<digit>" with a syncable id; none for any other key.
std::optional<ThemeKey> ParseThemeKey(std::string_view key);

struct ThemeRecord {
  using Kind = Record::Kind;  // kNone (part rows without a head), kBroken, kUnknownVersion (a later format: never overwritten), kLive, kDeleted
  Kind kind = Kind::kNone;
  std::string hash;      // kLive: of the payload; kDeleted: of the version deleted; kBroken: what the head says, if it says one
  size_t bytes = 0;      // kLive: the payload's length
  ThemeContent content;  // kLive
  std::string problem;   // kBroken: why
  std::set<int> parts;   // the part rows there are, whatever the head says: a write removes those it does not replace
  std::map<int, int64_t> row_bytes;  // what each row counts for in the synced state, at least (SPEC 6.8), by part number; -1: the head
  bool queued = false;   // a command of this computer's for it still waits for the Hub (the rows already show it)
  // The head row's journal seq, from ReadThemeRecords: it differs after every write, also one that changes nothing. 0 when not known: there is no head, or the state
  // was loaded since the row was written (a serialized state carries no seq, so a restart forgets it).
  int64_t seq = 0;
};
// The records by theme id, from {"theme.<id>": value, ...}. Keys that are not theme keys, and ids that may not travel, are left out. Records are untrusted input.
std::map<std::string, ThemeRecord> ThemeRecordsFrom(const Crypto& crypto, const Json& records);
// The command that writes one theme (the head, every part, and the removal of part rows left over), so it applies at one place in the journal. Throws
// ProtocolError("BAD_THEME") for an id that may not travel or content ThemeContentProblem refuses. `present`: the part rows the records have now.
Json ThemePutCommand(const Crypto& crypto, const std::string& id, const ThemeContent& content, const std::set<int>& present);
// The command that says a theme was deleted. `deleted`: the hash of the version deleted.
Json ThemeDeleteCommand(const std::string& id, const std::string& deleted, const std::set<int>& present);

// What a joined computer may send of the `settings` collection: every op a collection.put or collection.delete of a theme key, with a value of exactly the shapes
// above. DesktopReplica's guard (queue and send) uses it; a command with anything else in it is refused whole.
bool ThemeOpsAllowed(const Json& ops);

// ---- The plan (design: the three-way rules) ----

// One theme folder, as the host found it. A folder that is not there has no entry (unless it only just went: `gone`).
struct ThemeFolder {
  // There, but nothing is to be done with it now: it or a file of it is a link, a file has a second hard link, it cannot be read, it is past the folders the
  // loader reads, it changed or went away less than kThemeQuietMillis ago. It is not sent, not overwritten and not removed.
  bool held = false;
  bool loads = true;  // ResolveUserThemes gave no error, judged on these very bytes. Only a theme that loads is sent.
  ThemeContent content;
  // The folder is not there any more, for less than kThemeQuietMillis. It is held like `held`, and counts as removed when the plan asks whether every theme is going.
  bool gone = false;
  // `held`, because the file system gave no answer about the folder or one of its files (an error, not "not there"). Whether it is there is not known. While any remembered theme
  // is in this state the plan sends no removal: the count that decides whether to ask "delete all?" would be short by one, and the one that cannot be seen may be the
  // one that was removed. It implies `held` (the plan treats it so even where `held` was left false), and it is never "back": a pass that could not look at the theme
  // changes nothing remembered about it, a question about deleting it included.
  bool unlooked = false;
};

// What is remembered of one theme (RecordBaseEntry, where every member is described). The host stores every member and gives them back as they were.
using ThemeBaseEntry = RecordBaseEntry;
using ThemeBase = RecordBase;
// For the moment sync is turned on: the first pass, and any later one for the same entries, deletes nothing. The host saves the base before its first plan.
void HoldThemeDeletions(ThemeBase* base);

// kReady (there, readable, not a link), kMissing (not there: it can be made, nothing is taken to have been deleted), kUnusable (unreadable or a link: nothing at all is done).
using ThemesDir = RecordPlace;

struct ThemeSyncInput {
  ThemesDir themes = ThemesDir::kUnusable;
  std::map<std::string, ThemeFolder> folders;  // by folder name
  std::map<std::string, ThemeRecord> records;  // ReadThemeRecords
  ThemeBase base;
  // The themes folder is not the one the base was made with (the host keeps its device and inode beside the base): this pass reads no entry of the base, so nothing is
  // deleted, a folder equal to its record is in step again and another one is DIFFERENT_THEME. The host forgets the whole base before it does this pass's steps.
  bool themes_folder_changed = false;
  // The themes whose deletion the person said yes to, of those the steps said MASS_DELETE_HELD for. Only these are released.
  std::set<std::string> confirm_mass_delete;
  // The synced state's size and its budget (SPEC 6.8), from ReadThemeRecords: nothing is sent that could pass it.
  int64_t state_bytes = 0;
  int64_t state_budget = kStateBudget;
};

// What the `themeRecords` action (DesktopHub, DesktopReplica) answers, from a replica: {"ok":true,"records":{"theme.<id>":..},"seqs":{"<id>":n},"queued":["<id>"],
// "stateBytes":n,"stateBudget":n}. The `settings` records whose key starts "theme.", with this computer's waiting commands applied over the confirmed ones as the view
// has them; `seqs`: the journal seq of each head row, where known (ThemeRecord::seq); `queued`: the themes the waiting commands write; `stateBytes`: the whole state's
// size with them, never under the view's (while commands wait it can be over). Only the theme rows are copied.
Json ThemeRecordsAnswer(const State& confirmed, const std::vector<Replica::Pending>& waiting);
// That answer into `input`: records (with their seq and queued), state_bytes and state_budget. False, and no records, when the answer is not one: then do not plan. Never throws.
bool ReadThemeRecords(const crescent_crypto* crypto, const std::string& answer, ThemeSyncInput* input);

struct ThemeStep {
  // kNone, kSend (run `command`), kDownload (make the folder with `content`; stop if it has appeared), kTake (back the folder up, then give it `content`),
  // kTombstone (run `command`), kRemove (move the whole folder to the backups).
  using Action = RecordStep::Action;
  std::string id;
  Action action = Action::kNone;
  bool synced = false;  // once done, the theme is kept the same on this person's computers
  // Why it is not synced; empty when it is, or when there is nothing to say: "HELD", "NOT_LOADING", a ThemeContentProblem, "DIFFERENT_THEME" (another computer
  // has another theme of this name), "DELETED_ELSEWHERE", "NEWER_RECORD", "BAD_RECORD", "VAULT_FULL" (a limit, the synced state's budget, or a send that did not
  // take), "TOO_MANY_FOLDERS", "MASS_DELETE_HELD" (every synced theme was gone from here at once: nothing is deleted until the person says so).
  std::string reason;
  // The hash of the folder the plan was made from, empty when there was none (or it is not text): look again before writing, and stop if it differs.
  std::string expected;
  std::string hash;      // of what the folder and the record hold once done (kSend, kDownload, kTake); the version deleted (kTombstone)
  ThemeContent content;  // kSend, kDownload, kTake
  std::string command;   // kSend, kTombstone: the arguments of the `command` action
  // The base entry of this theme once the step is done; none: drop it. For kSend and kTombstone "done" means the `command` action answered ok. Do not wait for the
  // records to show it: the entry of a send says what was sent over what, so one that did not take is neither repeated blindly nor overwritten by the old version.
  std::optional<ThemeBaseEntry> base;
};
// The theme kind of the record engine (record_sync.h): "settings", "theme.", actor "theme-sync", the limits above, ids SyncableThemeId, payloads ThemePayload.
const RecordKind& ThemeRecordKind();
// The plan's input in the engine's terms (a folder's content as its payload and ThemeContentProblem), and the engine's steps as theme steps (the content of a kSend from the
// folder, of a kDownload and kTake from the record). For theme_host.h's passes. None when a folder cannot be told in the engine's terms.
std::optional<RecordSyncInput> ThemeRecordInput(const ThemeSyncInput& input);
std::vector<ThemeStep> ThemeStepsFrom(const std::vector<RecordStep>& steps, const ThemeSyncInput& input);
// One step for every theme there is a folder, a record or a base entry of (none when the themes folder is unusable). Never throws: a failure gives no steps.
std::vector<ThemeStep> PlanThemeSync(const crescent_crypto* crypto, const ThemeSyncInput& input);
// The step is done: `base` is brought up to date. Call it for the kNone steps too.
void FinishThemeStep(const ThemeStep& step, ThemeBase* base);

}  // namespace crescent::sync
