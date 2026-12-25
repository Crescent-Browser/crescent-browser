// Copyright 2026 Crescent Authors. MIT License.
// Entry sync, the pure half (docs/plans/v0.2/entry-sync.md): one entry of a config file (one setting, one rule, one menu node, one command) travels as one row of the vault's `settings`
// collection. This file holds the two shapes of a row and their sizes, the one command a computer may send, the plan that brings a file's entries and the vault's rows together,
// and the notes a computer keeps between runs. No file I/O, no clock, no command is made here.
//
// Nothing is decided by a guess: two different edits, an edit against a deletion, and an entry that is gone from its file are questions for the person (EntryStep::question).
// record_sync.h, the engine of theme records, decides those by itself and is not used; its quiet time, its waits after a failure and the folder's marker are
// (record_host.h: RecordQuietTime with the file's name as the id and its text as the payload, RecordRetries, RecordMarker).
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/sync/crypto.h"
#include "native/core/sync/json.h"
#include "native/core/sync/model.h"
#include "native/core/sync/record_host.h"

namespace crescent::sync {

// ---- Rows ----

inline constexpr char kEntryPrefix[] = "cfg.";
inline constexpr char kEntryActorName[] = "entry-sync";
inline constexpr int64_t kEntryRowVersion = 1;
inline constexpr size_t kMaxEntryRowBytes = 4096;               // the canonical value of a row, wrapper included
inline constexpr int64_t kMaxEntryVaultBytes = 1024 * 1024;     // every `cfg.` row together, deletions and rows of unknown kinds included
inline constexpr size_t kEntriesSentPerPass = 20;               // for the caller: at most this many commands, then it looks again
inline constexpr size_t kMaxEntryNotesBytes = 8 * 1024 * 1024;  // the notes of a full vault are smaller; more is not read, and not written

enum class EntryKind { kSetting, kRule, kMenu, kPanel, kWidget, kMode, kCommand };
struct EntryKey {
  EntryKind kind = EntryKind::kSetting;
  std::string id;
  bool operator==(const EntryKey&) const = default;
};
// "cfg.set.appearance.tab_size" and its siblings; none for any other key: another kind, an id that is not one, and a setting that does not sync. Used for what is sent and for
// what arrives, so a row of a key this build does not know is ignored at both ends.
std::optional<EntryKey> ParseEntryKey(std::string_view key);
std::string FormatEntryKey(const EntryKey& key);
// The kind that a key names, also when its id is not one: a command here can have a name that is too long to sync.
std::optional<EntryKind> EntryKindOf(std::string_view key);
// What such a key has for an id, also when it is none. The key itself, when it names no kind.
std::string EntryIdOf(const std::string& key);
// The config file an entry is in, below the config folder: "settings.toml", "modes/focus.toml".
std::string EntryFileName(const EntryKey& key);
// Each mode is a file of its own in here.
inline constexpr char kEntryModesFolder[] = "modes/";
// "appearance.tab_size": the settings that sync, and no others. All of them only change how Crescent looks. A key added to the settings map does not sync until it is added here.
const std::vector<std::string>& SyncedSettings();

// What a widget, a mode, a panel and a command may hold to travel (SPEC 6.15); true for every other kind. A panel never has `open_at_start`: that one field stays on each computer (MakeLayoutAdapter). A widget can run a program, so it travels only as a mod's line (`source` begins with "mod:") or hidden,
// and never with `exec`. A mode travels only when it sets nothing but SyncedSettings and each of its widgets may travel. This is the one place that says so: ReadEntryRow and EntryOpsAllowed
// ask it, so a row with another value is unsupported and is never sent, and the plan asks it for its reason. A command may hold no program, no path, no mode and no step that names an entry of commands.jsonc. (Whether a command of Crescent's own
// that a step names starts something is for the file's reader to say, MakeCommandsAdapter.)
bool EntryMayTravel(EntryKind kind, const Json& value);
// Of these kinds nothing that another computer wrote is installed before the person has said so here, for that very version: a command can take a word of the command bar and send what is typed there to a
// site. (What another computer took out goes without a question, as for every kind.)
bool EntryAsksFirst(EntryKind kind);

// The version of an entry: the hex SHA-256 of the canonical JSON of its value, kEntryDeleted for a deletion, empty for "not there".
inline constexpr char kEntryDeleted[] = "deleted";
// Only as a base: the entry was here and was synced, and which version the two sides last had in common is not known (an answer or a write was cut short). Any difference is asked, and so is
// an entry that is gone; with no base at all it would be taken from the vault again.
inline constexpr char kEntryUnsure[] = "unsure";
std::string EntryVersion(const Crypto& crypto, std::string_view canonical_value);

// {"v":1,"value":..}. `canonical_value` is canonical JSON. None when it is not, or holds a null.
std::optional<Json> EntryRow(std::string_view canonical_value);
// {"v":1,"deleted":true,"hash":..}. `version`: the version that is deleted, a hash.
std::optional<Json> EntryDeletionRow(const std::string& version);
// What a row counts for in the synced state (SPEC 6.8). One that is sent has the scope "all"; one that is there may have another, or none (empty).
int64_t EntryRowBytes(const std::string& key, const Json& row, std::string_view scope = "all");

struct EntryRecord {
  enum class Kind {
    kNone,         // no row
    kLive,
    kDeleted,
    kUnsupported,  // a later `v`, another shape, another scope, an unknown field; the reader of the file sets it too, for a value it would refuse (docs 4.4)
  };
  Kind kind = Kind::kNone;
  std::string version;  // kLive: of `value`; kDeleted: kEntryDeleted
  std::string value;    // kLive: canonical JSON
  int64_t bytes = 0;    // what the row counts for, with its own scope
  // The rest is not in the row; the replica knows it (entry_rows.h). What is not filled in is not known, and is never taken for "none": the plan then asks, or holds.
  int64_t seq = 0;              // the journal number of the row's last write, or of the state it was loaded with; 0: not known. An answer is not carried out then
  // The command of this computer's for it that has not come back from the Hub, by the name of its attempt (EntrySent::attempt, which the replica keeps with the command); empty: none waits.
  // One that waits and whose name was not kept is any other text ("?"). A key that was sent and has no row needs a record too (kNone), to say this.
  std::optional<std::string> waiting;
  // Versions of this row that a command replaced whose writer had not seen them (its baseSeq is below their seq, and it is another device's): a command that waited in a queue, or two
  // that crossed. A version leaves the set when it is written again. A computer that still holds one is asked instead of losing it.
  std::optional<std::set<std::string>> unseen;
  // When `unseen` is not known, because this computer took the row from a snapshot and not from the journal: the versions it does know to have been replaced by a writer who had seen them.
  // Any other may have been replaced unseen. Without this a computer that joined late would be asked about every change of the others for ever. The replica (entry_rows.h) tells it so too
  // once any version was replaced unseen: what was seen before that may be unknown to the writer of the row that is there now.
  std::set<std::string> seen = {};
  // The last command of this computer's for it was taken back before it had an effect: a row that is as it was does not say then that the command was dropped by a full vault.
  bool taken_back = false;
  // kUnsupported: a row of this build's format, with a value that this computer does not take. A newer Crescent may not help.
  bool refused = false;
};
// One row. Never throws: what is not one of the two shapes, or may not travel, is kUnsupported. `scope`: the row's.
EntryRecord ReadEntryRow(const Crypto& crypto, const std::string& key, const Json& value, std::string_view scope);

// ---- The command ----

// {"actor":..,"ops":[one put]}.
Json EntryCommand(const std::string& key, Json row);
// What a joined computer may send of entry rows: exactly one op, a put on `settings` with a key ParseEntryKey knows, scope "all" and one of the two shapes, with a value that may travel, within the size. A mixture, a
// second op and a collection.delete are refused whole. The guard of DesktopReplica asks it before a queued command goes out, and `entryCommand` (entry_rows.h) before one is made.
bool EntryOpsAllowed(const Json& ops);

struct EntryVaultSize {
  int64_t entry_bytes = 0;  // every `cfg.` row
  int64_t state_bytes = 0;  // the whole state
  int64_t state_budget = kStateBudget;
};
// Whether `row` may be written over one that counts `bytes_now` (0: none). What does not grow always may. A deletion is not held by the entries' cap, or a full list could never shrink;
// the state's budget holds for both, since past it the op would be accepted and then dropped. The plan asks this of each entry alone, with the sizes it was given; `entryCommand` asks it
// again with the state of its moment, so what a pass sends together is not summed up here.
bool EntryFits(const EntryVaultSize& size, int64_t bytes_now, const std::string& key, const Json& row);

// ---- What is remembered of one entry ----

// A command for the entry, saved before it is made. Its answer can be lost, and the command can be dropped by a full vault, so the rows say what became of it, not the answer.
struct EntrySent {
  std::string attempt;      // which command it is: the id of the notes and a number, never given twice. An answer, and a command that is seen waiting, count only for the same one
  std::string version;      // what was sent
  std::string over;         // the row's version then
  int64_t over_seq = 0;     // and its EntryRecord::seq
  int64_t state_bytes = 0;  // the whole state then, or the largest it has been seen at since
  bool queued = false;      // the command was made (`entryCommand` said so, or it was seen waiting): once it waits no more, a row that is as it was says that it was dropped. Without it a
                            // row that has `version` proves nothing: another computer may have written the same
  bool operator==(const EntrySent&) const = default;
};
// What the person said, for exactly these two versions and this write of the row. It stays until it is carried out or one of them changed: the same version that was written again since is
// another question. (The same version here again is not: it is what the person was shown.)
struct EntryAnswer {
  std::string here, record;
  int64_t record_seq = 0;  // the row's EntryRecord::seq. 0 is not known, and never the same number. (Not asked for `leave`, which is of the two versions alone.)
  bool use_here = false;  // "Use this computer's" and "Remove on all computers"; else "Use the others'" and "Put them back"
  bool leave = false;     // to kArrived only: "Leave it out". Without `use_here`. It is never kept as an answer: the note says it then (EntryNote::left)
  bool operator==(const EntryAnswer&) const = default;
};
// What the person left out (kArrived): this version of the others' (or kEntryDeleted) beside this one here (empty: none). It is not asked again until one of the two is another, whatever is known of the row by then. Who wrote the row, and when, does not matter: the
// person said no to what it holds.
struct EntryLeft {
  std::string here, record;
  bool operator==(const EntryLeft&) const = default;
};
struct EntryNote {
  std::string base;  // the version the file and the row last had in common, or kEntryUnsure; empty: none, and as far as is known the entry never was in the file
  std::optional<EntrySent> sent{};
  std::optional<EntryAnswer> answer{};
  std::optional<EntryLeft> left{};
  bool operator==(const EntryNote&) const = default;
};
using EntryNoteMap = std::map<std::string, EntryNote>;  // by row key

// ---- The plan ----

// One entry of the file. An entry the reader refuses is there too: one that is missing from the map is gone.
struct EntryHere {
  std::string value;    // canonical JSON; empty: it has none that can travel, and then nothing at all is done with it
  std::string problem;  // why it is not sent (below), or empty. It can still be replaced by a record.
};
// The words for `problem` and EntryStep::reason. Settings has the sentences (docs 6.2).
inline constexpr char kEntryHasMistake[] = "HAS_MISTAKE";        // the reader refuses it, or canonical JSON cannot hold it
inline constexpr char kEntryNamesProgram[] = "NAMES_PROGRAM";    // for rules and menus (row 6)
inline constexpr char kEntryHoldsSecret[] = "HOLDS_SECRET";      // for the scanner's answer (row 6): the adapter sets it when LooksLikeSecret is true of a string of the entry
inline constexpr char kEntryStaysHere[] = "STAYS_HERE";          // a widget or a mode that does not travel (EntryMayTravel)
inline constexpr char kEntryLeftOut[] = "LEFT_OUT";              // EntryNote::left
inline constexpr char kEntryTooLarge[] = "TOO_LARGE";
inline constexpr char kEntryVaultFull[] = "VAULT_FULL";          // past the cap, or a command that did not take
inline constexpr char kEntryNewerRecord[] = "NEWER_RECORD";      // the record is kUnsupported
inline constexpr char kEntryRefusedRecord[] = "NOT_USABLE";      // the same, and EntryRecord::refused
inline constexpr char kEntryOnItsWay[] = "ON_ITS_WAY";           // a command of this computer's for it waits
inline constexpr char kEntryNotEditable[] = "NOT_EDITABLE";      // written in a way Crescent does not change (entry_files.h)
// Of rules, menus and the layout (entry_tables.h). They hold an entry of this computer back, and a change from another one while it cannot be used here.
inline constexpr char kEntryUnknownCommand[] = "UNKNOWN_COMMAND";  // names a command, or an entry of commands.jsonc, that this computer does not have
inline constexpr char kEntryNoGroup[] = "NO_GROUP";                // the menu group it is in is not there, or is held back itself
inline constexpr char kEntryTooMany[] = "TOO_MANY";                // past the most rules or nodes the reader takes
inline constexpr char kEntryProgramStays[] = "PROGRAM_STAYS";      // gone on the others, and it names a program on this computer: by now it is this computer's own
inline constexpr char kEntrySameMod[] = "SAME_MOD";                // a panel (entry_tables.h) for a mod that another panel of the file is for already
// Of commands (entry_tables.h). Nothing is done with one that has any of these: it has no value.
inline constexpr char kEntryNameTooLong[] = "NAME_TOO_LONG";    // for a key of the vault; the file allows it
inline constexpr char kEntryRunsOwn[] = "RUNS_OWN";             // a step names another command of the person's, or one of the file that Crescent ships
inline constexpr char kEntryForeignSite[] = "FOREIGN_SITE";     // the site of an address is not in plain letters
inline constexpr char kEntryAddressWord[] = "ADDRESS_WORD";     // answers to a word that can pass for an address
// Why what the person said to take was not written (EntryHost). kEntryNotAFile is another.
inline constexpr char kEntryReadOnly[] = "READ_ONLY";
inline constexpr char kEntryFileChanged[] = "FILE_CHANGED";     // between the look and the write
inline constexpr char kEntryNoCopy[] = "NO_COPY";               // the file as it was could not be put into config-backups/
inline constexpr char kEntryNotWritten[] = "NOT_WRITTEN";       // for a reason that the card of the files says
inline constexpr char kEntryNamesHome[] = "NAMES_HOME";         // holds the path of the home folder. This one and the next have a value: such a command can still be replaced, and added when it arrives (EntryHeldFromSending)
inline constexpr char kEntryHomeNotKnown[] = "HOME_NOT_KNOWN";  // it is not known which folder that is, so nothing is sent
// A rule for what leaves, and none for what is written here.
inline bool EntryHeldFromSending(std::string_view problem) { return problem == kEntryNamesHome || problem == kEntryHomeNotKnown; }
// Why the entry is this computer's alone: it names a program, holds what stays here, or a text that looks like a secret. Empty: it is not. No other computer changes it then, and nobody is
// asked whether one may: "Use the others'" would take away what was never sent, and the question would show it.
std::string EntryOwnFor(const std::string& key, const EntryHere* here);
// The reason that is said for `own`. `gone`: the others have taken the entry out.
std::string EntryStaysFor(const std::string& own, bool gone);
// Of modes (entry_modes.h). Nothing at all is done with a mode that has one of the first three: its file says nothing for certain. It holds no other mode.
inline constexpr char kEntryNotAFile[] = "NOT_A_FILE";      // a link, a folder, a file with a second name or another user's
inline constexpr char kEntryUnreadable[] = "UNREADABLE";    // the file system failed
inline constexpr char kEntryOtherName[] = "OTHER_NAME";     // the disk finds the file by another name than the one it has: Focus.toml for focus.toml
inline constexpr char kEntryUnsettled[] = "UNSETTLED";      // an earlier write of the file is not finished
inline constexpr char kEntryTooManyModes[] = "TOO_MANY_MODES";  // past the most the browser reads
inline constexpr char kEntryHoldsRows[] = "HOLDS_ROWS";            // a group that is gone, or no group any more, on the others, with rows in it here

struct EntryPlanInput {
  // False: the file does not parse, is a link, cannot be read, or changed less than the quiet time ago. There are no steps then: nothing is sent, taken, asked or remembered. A file that
  // is not there, or is empty, is usable and has no entries.
  bool usable = false;
  std::map<std::string, EntryHere> here;       // by row key, only keys of this file
  std::map<std::string, EntryRecord> records;  // the same
  EntryNoteMap notes;                          // the same
  EntryVaultSize size;
};

struct EntryStep {
  enum class Action {
    kNone,
    kSend,          // `value`
    kSendDeletion,  // of the version `record`; only ever after an answer
    kTake,          // write `value` into the file
    kRemove,        // take the entry out of the file
  };
  enum class Question {
    kNone,
    kDiffers,  // "different on this computer and on your others"
    kGone,     // "gone from the file here"
    kArrived,  // of a kind that asks first (EntryAsksFirst): new, or changed there and not here, or different and the one here cannot be sent. It can be taken or left
  };
  std::string key;
  Action action = Action::kNone;
  Question question = Question::kNone;  // with kNone only
  bool synced = false;                  // in step, and there
  std::string reason;                   // why nothing is done; empty when it is in step, asked or acted on. With kArrived: why the one here cannot be sent, if it cannot
  std::string value;                    // kSend, kTake: canonical JSON
  std::string here, record;             // the versions the step was made from; the command is refused when the row is not `record` with this number any more, and an answer is bound to all three
  int64_t record_seq = 0;
  EntryNote note;                       // what is remembered from now on, before the step is done
};
// One step for every key there is an entry, a row or a note of. Never throws: a failure gives no steps.
// A menu group that would be taken out while something in it stays is asked about (kDiffers, against a deletion) with what is in it: alone it would leave rows without a group.
std::vector<EntryStep> PlanEntries(const crescent_crypto* crypto, const EntryPlanInput& input);

// ---- The notes ----

// A write of a file that has begun, saved after the new text is whole in a file beside it and before the two are exchanged.
struct EntryIntent {
  std::string from;  // SHA-256 of the old text, empty when there was no file
  std::string to;    // SHA-256 of the new text; empty when the file goes (a mode)
  std::string temp;  // the name of the file beside it: it holds the new text until the exchange, and the old text from then until it is removed
  std::map<std::string, std::string> entries;  // the entries that change, by row key, with their new versions
  // Which file is which (entry_files.cc): a file with the old or the new text that is not the very file is a later save of that text. Empty: not known, or there was no file.
  std::string from_file = {}, to_file = {};
  std::string folder = {};     // the config folder it was begun in, by its path: what is in another one says nothing of it
  std::string folder_id = {};  // and which folder that was, "device.inode": another one can have the path by now (entry_files.h EntryIntentIsHere)
  bool operator==(const EntryIntent&) const = default;
};
struct EntryNotes {
  std::string id;           // 32 lower-case hex digits, given at the first use (CheckEntryNotes); empty: these are no notes yet
  int64_t count = 0;        // raised by every save (SaveEntryNotesFile)
  int64_t attempts = 0;     // the number of the last attempt
  std::string vault, device, config_folder;  // where they were made; all empty: nowhere yet
  RecordMarker marker;
  EntryNoteMap entries;
  std::map<std::string, EntryIntent> intents;  // by file name: at most one each
  // Of menu nodes: the version sync wrote into the file, for as long as the file has it (EntryArrived), or kEntryUnsure. It is not a base: it outlives the vault, or a row that came from one
  // vault would be this computer's own in the next. The text has it only when there is one.
  std::map<std::string, std::string> arrived = {};
  bool operator==(const EntryNotes&) const = default;
};
// The names fs::PublishFile gives a file beside. The notes hold no other, and only a file with such a name is ever looked at, moved or removed.
bool IsEntryTempName(std::string_view name);
// Canonical JSON. Empty when they cannot be written.
std::string WriteEntryNotes(const EntryNotes& notes);
enum class EntryNotesRead {
  kOk,
  kNewer,    // a later format
  kDamaged,  // anything else that is not whole notes: an empty file, one past kMaxEntryNotesBytes, a number below 0, an intent with the entry of another file
  kUnreadable,  // the file system failed, or it is not a plain file (ReadEntryNotesFile, entry_files.h)
};
// With all but kOk `notes` is empty and must not be used: entry sync does not run. They are never taken for no notes, which would bring back what the person removed. A file that is
// not there is the caller's to tell apart, and is the only thing that means empty notes.
EntryNotesRead ReadEntryNotes(std::string_view text, EntryNotes* notes);

// What the browser keeps of the notes in another place (the Profile's preferences), taken from them after every save that was done. It never goes back for the same id. A crash can lose the
// last few of its writes: notes that are older by only those pass for the newest.
struct EntryCheckpoint {
  std::string id;
  int64_t count = 0;
  bool operator==(const EntryCheckpoint&) const = default;
};
enum class EntryNotesCheck {
  kGood,
  kFirstUse,  // no notes and no checkpoint. The notes have their id now: save them
  kLost,      // the notes are missing, older than the checkpoint or others, or there is no checkpoint for them. All they knew is unsure now, so every difference is asked: save them
  kNotYet,    // they are lost, and which rows there are was not said: nothing may be done
};
// Before anything else is done with notes that were read. `row_keys`: of every `cfg.` row the vault has here, and of every command of this computer's for one that waits; none: not known yet.
// Rows never vanish, so an entry with neither was never shared. (One that was never sent, and is taken out before the first plan after the notes were lost, is not known any more.)
// `fresh_id`: 32 random lower-case hex digits.
EntryNotesCheck CheckEntryNotes(const std::optional<EntryCheckpoint>& checkpoint, const std::optional<std::vector<std::string>>& row_keys, const std::string& fresh_id, EntryNotes* notes);

// Every base, command and answer is forgotten. An intent stays, without its entries: the file beside is still to be put right.
void ForgetEntries(EntryNotes* notes);
// Brings the notes to this computer's place, before anything else. Another vault or device, or another config folder, forgets the entries. An intent of another config folder is dropped too:
// `left_behind` gets the path of each file such a write may have left there, which can be a save of the person's. Tell them BEFORE the notes are saved: nothing knows of it afterwards.
// True when the notes changed. Notes that are of no place yet take this one, with what they hold.
bool BindEntryNotes(EntryNotes* notes, const std::string& vault, const std::string& device, const std::string& config_folder, std::vector<std::string>* left_behind);
// The folder is not the one the notes were made with (RecordFolderChanged): call ForgetEntries, and renew the marker. Without a marker in the notes there is nothing to compare, so the marker
// is renewed before the first plan.
bool EntryFolderChanged(const EntryNotes& notes, const std::optional<RecordMarker>& found);

// Whether an entry of the file came from another computer and is as it came: what a menu row may do depends on it (docs 5.2). It is this computer's own once it was seen with another
// version, so after any edit here. When it is not known (the notes were lost, or two saves met), every version counts until the next plan, and the one of that plan from then on.
bool EntryArrived(const EntryNotes& notes, const std::string& key, const std::string& version);
// Nothing is known of where the entries came from any more.
void DistrustArrivals(EntryNotes* notes);

// The notes of the steps, taken over. Do it, and save them, before the first step is carried out.
void NoteEntryPlan(const std::vector<EntryStep>& steps, EntryNotes* notes);
// A kSend or kSendDeletion is about to be made. Save the notes before the command is. Returns the attempt's name, for the command and for its answer; empty for another step.
std::string NoteEntrySend(const EntryStep& step, int64_t state_bytes, EntryNotes* notes);
// The answer to that attempt; one to any other than the last is ignored, however late it comes. `queued`: the command was made, whether or not it has arrived; else it was refused, and what
// was remembered before it is again. With no answer at all call nothing: the rows say what became of it.
void NoteEntrySent(const EntryStep& step, const std::string& attempt, bool queued, EntryNotes* notes);

// The replacement of `file` is done: the entries of its intent have their new versions in common with the vault, and the intent is dropped.
void FinishEntryIntent(const std::string& file, EntryNotes* notes);
// The same when it is not known whether it was done: at the next start, or after a failure.
enum class EntryCut {
  kNotMade,   // the file beside it still holds the new text, so the exchange was not made or was taken back: the bases stay
  kNotKnown,  // nothing is beside it, or the old text is
  kAskAll,    // two texts of the person's and no way to tell which is the later, or the disk could not say that it has the names: every entry of the file is unsure
};
// `text_hash`: of the file now, empty when there is none. `here`: the versions of the entries that are in the file now; one that has none is there with an empty version.
void SettleEntryIntent(const std::string& file, const std::string& text_hash, EntryCut cut, const std::map<std::string, std::string>& here, EntryNotes* notes);
// Every entry of `file`, and each of `keys`, is unsure. The intent stays, without its entries: whatever becomes of the write now, they stay unsure.
void DistrustEntryFile(const std::string& file, const std::set<std::string>& keys, EntryNotes* notes);

}  // namespace crescent::sync
