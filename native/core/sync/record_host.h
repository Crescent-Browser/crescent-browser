// Copyright 2026 Crescent Authors. MIT License.
// What a computer that syncs a kind of record keeps and decides around the plan (record_sync.h; docs/plans/v0.2/sync-phase-1.md section 6): the memory it saves between
// runs, the marker that says which folder the memory was made with, the quiet time, the person's answers to the question about deleting, and what to say of each entry.
// Lifted from theme_host.h: everything that does not know what a theme is. Pure: no file I/O and no clock.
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

#include "native/core/sync/record_sync.h"

namespace crescent::sync {

// ---- The names in the config folder (docs/plans/v0.2/sync-phase-1.md 3.2 and 3.3) ----
// The config folder's own marker: the same format as the one in themes/ (kThemeMarkerName), in the root, for the kinds that live in the root's files and folders.
inline constexpr char kConfigMarkerName[] = ".sync-marker";
// The start of the name of the file the marker is written whole in, beside its name, before one rename gives it that name: `.sync-marker.new-` and 16 random hex digits, made
// for one write and removed only by that write (config_sync_files.h). It never holds anything a reader should use; one that a crash left stays, and is not read or removed.
inline constexpr char kConfigMarkerTempPrefix[] = ".sync-marker.new-";
// Copies of what a synced change replaces or removes, <config folder>/config-backups/<item>/<UTC time>[-n]/<last name of the item>. Never synced, never read by the loader.
inline constexpr char kConfigBackupsFolderName[] = "config-backups";
inline constexpr size_t kConfigBackupsKept = 10;  // of each item, the newest

// ---- The marker ----
// A small file in the folder: a random id of that folder and a generation that counts the passes that changed the memory.
struct RecordMarker {
  std::string folder;  // 32 hex characters
  int64_t generation = 0;
  bool empty() const { return folder.empty(); }
  bool operator==(const RecordMarker&) const = default;
};
std::string FormatRecordMarker(const RecordMarker& marker);
std::optional<RecordMarker> ParseRecordMarker(std::string_view text);

// ---- The memory ----
// An entry whose files are being replaced: saved before the first of them is, and dropped once the folder is whole again. One found here after a restart was
// interrupted: the host finishes it or puts the copy back before it reads the folder, and sends nothing of that folder meanwhile.
struct RecordTaking {
  std::string from;    // the version being replaced (RecordHash)
  std::string to;      // the version being written
  std::string backup;  // the name of the folder that holds `from`, under the kind's backups/<id>
  bool operator==(const RecordTaking&) const = default;
};
struct RecordMemory {
  bool on = false;  // sync was on at the last look
  // Where the memory was made. Another vault, device or config folder remembers nothing of this one.
  std::string vault;
  std::string device;
  std::string config_folder;
  RecordMarker marker;
  RecordBase base;
  std::set<std::string> confirmed;  // ids whose deletion the person said yes to, until it is accepted or no longer asked for
  std::map<std::string, RecordTaking> taking;  // by id; they are of the config folder, whatever vault or device the rest is of
  bool operator==(const RecordMemory&) const = default;
};
// The memory as the host saves it: canonical JSON, the base under RecordKind::memory_key. Empty when it cannot be written (text that is not UTF-8).
std::string WriteRecordMemory(const RecordKind& kind, const RecordMemory& memory);
// False for anything that is not a whole memory: then nothing is remembered, which deletes nothing.
bool ReadRecordMemory(const RecordKind& kind, std::string_view text, RecordMemory* memory);
// Whether `now` must be written over `saved`, which is what the disk has. A send's size of the synced state that only grew is bookkeeping: an older value only makes
// the next send wait for more room.
bool RecordMemoryNeedsSaving(const RecordMemory& saved, const RecordMemory& now);
// Whether an entry came or went, or its version or its right to delete changed: what the marker counts.
bool RecordBaseMoved(const RecordBase& before, const RecordBase& after);
// Brings the memory to this computer's place before a pass. When sync has just been turned on, no remembered entry may delete anything (HoldRecordDeletions).
// True when it changed: the host saves it before it plans.
bool BindRecordMemory(RecordMemory* memory, const std::string& vault, const std::string& device, const std::string& config_folder);
// Sync was switched off. True when it changed.
bool TurnOffRecordMemory(RecordMemory* memory);

// ---- The person's answers to the question about deleting every synced entry ----
void ConfirmRecordDeletions(RecordMemory* memory, const std::vector<std::string>& ids);  // "Delete everywhere"
void RefuseRecordDeletions(RecordMemory* memory);                                        // "Bring them back"

// ---- A pass ----
// The folder is not the one the memory was made with: there is a memory, and the marker is missing, names another folder, or has a lower generation (an older copy of
// the folder was put back).
bool RecordFolderChanged(const RecordMemory& memory, const std::optional<RecordMarker>& found);
// The marker to write after a pass that changed the base. `fresh_id`: 32 random hex characters, used when the folder has none.
RecordMarker NextRecordMarker(const RecordMemory& memory, const std::optional<RecordMarker>& found, const std::string& fresh_id);

struct RecordPass {
  bool folder_changed = false;  // the base was forgotten and the marker renewed: save the memory and write the marker before any step
  std::vector<RecordStep> steps;
};
// `input`: place, entries, records, state_bytes and state_budget; the rest comes from the memory, which is brought up to date with what the plan says of it.
RecordPass PlanRecordPass(const RecordKind& kind, const crescent_crypto* crypto, RecordSyncInput input, const std::optional<RecordMarker>& found,
                          const std::string& fresh_id, RecordMemory* memory);
// The step is done (FinishRecordStep, and an accepted deletion is no longer waiting for anything).
void FinishRecordPassStep(const RecordStep& step, RecordMemory* memory);

// ---- The quiet time ----
// For the host: an entry is sent only after this long without a change, and counts as removed only after that long gone. Until then it passes it as `held`.
inline constexpr int64_t kRecordQuietMillis = 10 * 1000;
class RecordQuietTime {
 public:
  // `entries`: as they were read. `known`: the ids remembered. Holds those that changed too recently and adds a `gone` entry for those that went too recently.
  // Returns the ids held for that and nothing else. `now_ms`: a clock that never goes back. A change is a different `payload` (any string that differs whenever the
  // entry differs, also where the entry has no payload to send), `held` or `loads`.
  std::set<std::string> Apply(std::map<std::string, RecordEntry>* entries, const std::set<std::string>& known, int64_t now_ms);
  // Sync wrote this entry itself, or removed it: neither is waited for.
  void Wrote(const std::string& id, const std::string& payload, int64_t now_ms);
  void Removed(const std::string& id);
  // How long until the next entry held by Apply has waited long enough; none while nothing waits.
  std::optional<int64_t> NextDue(int64_t now_ms) const;

 private:
  struct Seen {
    bool gone = false;
    bool held = false;
    bool loads = true;
    std::string payload;
    int64_t since = 0;
  };
  std::map<std::string, Seen> seen_;
};

// ---- A change here that failed ----
// An entry that could not be written is tried again after kRecordFirstRetryMillis, then twice as long each time up to kRecordLongestRetryMillis; a different change of it
// is tried at once.
inline constexpr int64_t kRecordFirstRetryMillis = 5 * 1000;
inline constexpr int64_t kRecordLongestRetryMillis = 5 * 60 * 1000;
class RecordRetries {
 public:
  // `what`: says which change this is (its kind and the versions on both sides). `now_ms`: a clock that never goes back.
  bool May(const std::string& id, const std::string& what, int64_t now_ms) const;
  void Failed(const std::string& id, const std::string& what, int64_t now_ms);
  void Done(const std::string& id);
  void Keep(const std::set<std::string>& ids);  // forgets every other id
  // How long until the next one may be tried again; none while nothing waits.
  std::optional<int64_t> NextDue(int64_t now_ms) const;

 private:
  struct Failure {
    std::string what;
    int64_t wait = 0;
    int64_t at = 0;
  };
  std::map<std::string, Failure> failed_;
};

// ---- A joined computer ----
// How the sync asks the replica (`call`: DesktopReplica::CallText). A command the replica accepted is queued there and sent at once. Nothing else sends, except the
// explicit `flush` (args: the vault, pinned like a command's): what an earlier try left waiting is sent, to that vault only. A question (status, records) and a refusal
// (WRONG_VAULT, NOT_LINKED) never send, since what already waits in the queue may be a change planned for another account's vault.
std::string AskReplicaForRecords(const std::function<std::string(const std::string&, const std::string&)>& call, const std::string& action, const std::string& args);

// ---- What to say ----
struct RecordStanding {
  std::string id;
  bool synced = false;
  std::string reason;  // RecordStep::reason
  bool operator==(const RecordStanding&) const = default;
};
using RecordStandings = std::map<std::string, RecordStanding>;
// Notes one step into `now`. `recent`: the entry is only waiting out the quiet time, so what was said before stands. `done`: the step was made (or asked nothing).
// `id`, `synced` and `reason` are the step's.
void NoteRecordStanding(const std::string& id, bool step_synced, const std::string& reason, bool recent, bool done, const RecordStandings& before, RecordStandings* now);
// The ids whose deletion waits for the person.
std::vector<std::string> RecordsAwaitingDeletion(const RecordStandings& standings);

}  // namespace crescent::sync
