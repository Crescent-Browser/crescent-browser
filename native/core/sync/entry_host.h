// Copyright 2026 Crescent Authors. MIT License.
// Entry sync's passes (docs/plans/v0.2/entry-sync.md, sections 1.4, 2, 3.1 and 6): what a computer with "Sync my customizations" on does, in which order, when it stops, and what it says.
// Everything that is decided is decided here. The browser (chromium/crescent/entry_sync_host.h) carries out one task at a time and hands its answer back; it asks where the computer
// stands anew before each answer, and a pass whose ground is gone ends there. No file I/O (but EntrySendHolds, which reads), no clock, no preference. POSIX only, like entry_files.h.
//
// One pass: `status`, what waits in the queue is sent, `entryRecords` for the keys of the rows, the file and the notes are read, `entryRecords` again, the plan, the file is written, and
// then the entries that go out, one command at a time. The plan is always made from rows that were asked for after the file was read, so a row that was written again meanwhile is
// planned as it is now: its older version is never written here. And right before each command the file is looked at once more: what was edited or undone since it was read is not sent, and
// everything is planned again.
//
// A pass belongs to one place. When the computer stands elsewhere, even for a moment, or an answer never came, the pass is given up (cancelled): no file is written for it and no command made,
// also not by a task that waits in a queue. What became of a command that was made is still noted.
//
// An undo is an edit. One that takes a change back which had arrived is sent like any other, and the others take it: they have it in common with the vault then and send nothing back.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "native/core/config/command_alone.h"
#include "native/core/config/commands_map.h"
#include "native/core/sync/config_link.h"
#include "native/core/sync/entry_adapter.h"
#include "native/core/sync/entry_files.h"
#include "native/core/sync/entry_rows.h"
#include "native/core/sync/entry_sync.h"
#include "native/core/sync/record_host.h"

namespace crescent::sync {

// ---- Before a plan: whose notes these are, and of which folder ----

struct EntryPreparation {
  enum class Kind {
    kReady,       // the notes are of this place now. Write `marker`, when there is one, and save the notes when they changed
    kTell,        // nothing was changed: `left_behind` has files nobody was told of, and the notes are the last to know them. Keep them where the person sees them, then prepare again
    kFolderGone,  // nothing was changed: the folder that the notes know is not there. It may be on a disk that comes back
  };
  Kind kind = Kind::kReady;
  std::vector<std::string> left_behind = {};
  bool folder_changed = false;                   // another folder, or an older copy of this one: everything the notes knew and every row is unsure now, so what is not here is asked too
  // To be written into the folder; the notes have it too. Before the notes are saved, so that the folder is not taken for another one after a stop. But with `folder_changed` after they were saved:
  // else a stop in between would leave an older copy with a new marker and notes that do not say so yet.
  std::optional<RecordMarker> marker = {};
};
// The first use and an older copy of the folder are told apart by the notes: at the first use they have nothing in common with the vault for this folder, so what the vault has is filled in. A
// folder that was synced here has its marker in the notes, with the entries it had. When the one at the path has another marker, none, or an older one, it is not that folder as it was.
// `told`: the files of `left_behind` that were kept already. `found`: the folder's marker. `fresh_id`: 32 random lower-case hex digits. `row_keys`: as for CheckEntryNotes.
EntryPreparation PrepareEntryNotes(const std::string& vault, const std::string& device, const std::string& config_folder, const std::vector<std::string>& told, bool folder_there,
                                   const std::optional<RecordMarker>& found, const std::string& fresh_id, const std::vector<std::string>& row_keys, EntryNotes* notes);
// Whether NoteEntryPlan will give the notes another base: what is in step already, where no file is written. The folder's marker is renewed first then (NextEntryMarker), so that an older copy of the
// folder is known as one. The base of a kTake or kRemove moves later, and the marker with it, after the file (MarkEntryFolder).
bool EntryBasesMove(const std::vector<EntryStep>& steps, const EntryNotes& notes);
// Whether the folder still has the marker that PrepareEntryNotes left it with, or a later one of the same folder. Asked again right before a base moves; EntryFolderChanged alone does not do
// for that, since notes without a base see no change.
bool EntryMarkerHolds(const EntryNotes& notes, const std::optional<RecordMarker>& found);
RecordMarker NextEntryMarker(const EntryNotes& notes, const std::optional<RecordMarker>& found, const std::string& fresh_id);
// Asked on the config folder's own sequence right before a command is noted and made: whether the folder is the very one the step was read from (`read_from`; none: it was not there), with its
// marker, no write is unsettled, and the entry still is what it was then (EntryStillAsPlanned). `folder`: at the path now. `found`: its marker. Reads the file. For a mode, whose `adapter` is the one of
// its own file (MakeModeAdapter), the same is asked of modes/: `modes_from` is the one it was read from (EntryFile::modes).
bool EntrySendHolds(const crescent_crypto* crypto, const EntryAdapter& adapter, const fs::Folder& folder, const std::optional<RecordMarker>& found, const std::optional<fs::Identity>& read_from,
                    const EntryStep& step, const EntryNotes& notes, const std::optional<fs::Identity>& modes_from = std::nullopt);
// The same look once more, by the vault, on its own sequence (`still_wanted` of DesktopReplica::CallTextWhile): it pulls from the Hub first, which can take long, and the person can edit or undo
// meanwhile. `marker`: the one the notes had at the look before.
bool EntryLastLook(const crescent_crypto* crypto, const EntryAdapter& adapter, const fs::Folder& folder, const std::optional<RecordMarker>& found, const std::optional<fs::Identity>& read_from,
                   const EntryStep& step, const RecordMarker& marker, const std::optional<fs::Identity>& modes_from = std::nullopt);

// ---- What the browser is asked to do, and what it answers ----

// Where this computer stands. The browser reads it anew each time.
struct EntryPlace {
  bool on = false;         // the switch, which only a person's click in Settings changes
  bool available = false;  // a Hub runs here or this computer joined one, and this run may read and write the person's config folder
  bool held = false;       // the Hub or the account link is being moved, or this computer has not pulled lately
  ConfigOwnerRead owner;   // whose vault the config folder syncs with
  ConfigParty party;       // whose vault is open now
  bool operator==(const EntryPlace&) const = default;
};

struct EntryNoteChange {
  enum class Kind { kSend, kAnswer } kind = Kind::kSend;  // NoteEntrySend, NoteEntrySent
  EntryStep step;
  int64_t state_bytes = 0;  // kSend
  std::string attempt;      // kAnswer
  bool made = false;        // kAnswer
};
void ChangeEntryNote(const EntryNoteChange& change, EntryNotes* notes);

struct EntryTask {
  enum class Kind {
    kNone,   // nothing now. EntryHost::look_in says when to look again
    kAsk,    // the vault: `action` with `args`. The answer goes to Answered. An "entryCommand" is made only while EntryLastLook says so
    kRead,   // `file` and the notes, on the config folder's own sequence. Read
    kWrite,  // `steps`, planned from the last answer to kRead. Written
    kNote,   // `change`, saved. Noted. For a kSend only when `file` still says what the step was made from (EntryStillAsPlanned), in the same `folder` with the same marker
  };
  Kind kind = Kind::kNone;
  std::string action = {}, args = {};
  std::string file = {};                     // "settings.toml"; "modes" for all modes (kEntryModesFile), and "modes/focus.toml" for the one that is sent
  std::optional<fs::Identity> folder = {};  // of the read the step was made from; none: it was not there
  std::optional<fs::Identity> modes = {};   // the same of modes/ (EntryFile::modes), for a mode
  RecordMarker marker = {};                  // of a command, and only of one: the folder's, with `file`, `folder` and `change.step`: what EntryLastLook compares
  std::string vault = {}, device = {};
  std::optional<EntryCheckpoint> checkpoint = {};
  std::vector<std::string> row_keys = {}, told = {};
  std::vector<EntryStep> steps = {};
  EntryNoteChange change = {};
};

struct EntryLook {
  std::string problem;             // why nothing may be done, as a sentence
  bool settled = false;
  bool notes_lost = false;         // the notes were missing or old
  bool folder_changed = false;     // EntryPreparation's
  std::vector<std::string> tell;   // EntryPreparation::left_behind: nothing else was done
  std::vector<std::string> left;   // of the ones told before, those that may still be there
  std::vector<std::string> saves;  // config-backups/saves/: below the config folder
  std::string set_aside;           // a sentence: a save of the person's was moved
  EntryFile file;
  std::map<std::string, EntryFile> modes;  // for the modes: each file (EntryModeFiles)
  EntryNotes notes;
};
struct EntryWritten {
  std::string problem;
  std::string set_aside;
  EntryWriteResult result;
  std::map<std::string, EntryWriteResult> files;  // for the modes: each one that was tried (EntryModesWritten). Empty: `result` is for all that was to be written
  EntryNotes notes;
};
struct EntryNoted {
  std::string problem;
  bool changed = false;  // a kSend that was not noted: the file or its folder is not as it was at the read any more
  EntryNotes notes;
};

// How a joined computer's replica is asked: AskReplicaForRecords. One whose only link is the single binding of an early build answers every command NOT_LINKED until that very link is made
// again (`link`, DesktopReplica::LinkProfile with the pair it has). That is done here, once, and the command is asked once more. No other link is made.
std::string AskReplicaForEntries(const std::function<std::string(const std::string& action, const std::string& args)>& call,
                                 const std::function<std::string(const std::string& local, const std::string& remote)>& link, const std::string& action, const std::string& args);

// ---- What is kept between runs, beside the notes ----
struct EntryKept {
  std::optional<EntryCheckpoint> checkpoint;
  std::string vault;              // the one of the last pass: what still waits is only looked for there once the switch is off
  std::vector<std::string> left;  // files that a write may have left in another config folder
  bool operator==(const EntryKept&) const = default;
};

// ---- What Settings shows ----
struct EntryShown {
  std::string key;
  std::string id;  // "appearance.tab_size"
  std::string name = {};  // what a person knows it by (EntryName, entry_tables.h)
  bool synced = false;
  EntryStep::Question question = EntryStep::Question::kNone;
  int64_t question_id = 0;            // of this question, while it is open: with these versions, this write of the row, this vault and this folder. No other question of a run has it
  std::string reason;                 // EntryStep::reason. Beside a question: why it could not be written the last time that the person said so
  std::string held_here;              // beside kArrived: why the one here cannot be sent, if it cannot
  std::string value, record_value;    // canonical JSON of the two versions, for a question; empty: deleted, or not there
  bool was_here = true;               // kGone: it is known that the file had it
  std::string here, record;           // the versions and the row's number that an answer is bound to
  int64_t record_seq = 0;
  std::string vault, folder;          // where it was asked: the vault, and the config folder by its path, which one it is there (fs::Identity), its marker and how often it was another
  bool operator==(const EntryShown&) const = default;
};
struct EntryView {
  bool on = false;
  bool available = false;
  bool paused = false;              // the account link is not this vault's: the theme host says why
  bool waiting = false;             // the Hub cannot be reached now, or other changes go first
  std::string problem;              // a sentence
  std::vector<EntryShown> entries;  // of the last plan
  std::vector<std::string> notices, left, saves;
  std::vector<std::string> on_its_way;  // the switch is off, and these entries are sent all the same: their commands were made before
  bool operator==(const EntryView&) const = default;
};

// EntryShown::reason, beside the words of entry_sync.h: the command came back and changed nothing, because the whole library is full.
inline constexpr char kEntryLibraryFull[] = "LIBRARY_FULL";
std::string EntryReasonText(const std::string& reason, const std::string& id);
// "Settings: 7 synced, 1 waiting, 1 not synced": waiting for an answer, or on its way; and what stays as it is, for the reason that EntryLines says. Empty when there is nothing to count. A line for each file that has entries.
std::string EntryCountText(const EntryView& view);
// The entries of one of the two questions, and the question with both versions of each. Empty when it is not asked.
std::vector<EntryShown> EntriesAsked(const EntryView& view, EntryStep::Question question);
// The same for the entries of one file: each file asks for itself.
std::vector<EntryShown> EntriesAsked(const EntryView& view, EntryStep::Question question, EntryKind kind);
std::string EntryQuestionText(const std::vector<EntryShown>& asked);
// The commands with a question. Each has a card of its own, since what is written is what was read: whole, with every sign that cannot be seen written out.
std::vector<EntryShown> EntryCommandsAsked(const EntryView& view);
struct EntryCommandCard {
  EntryCommandCard();
  EntryCommandCard(const EntryCommandCard&);
  EntryCommandCard(EntryCommandCard&&) noexcept;
  EntryCommandCard& operator=(const EntryCommandCard&);
  EntryCommandCard& operator=(EntryCommandCard&&) noexcept;
  ~EntryCommandCard();

  std::vector<std::string> lines;
  std::string take, take_row;    // the button that takes the others' version (Answer with use_here false), and what it is beside. Empty: it cannot be taken now, and `lines` says why
  std::string leave, leave_row;  // the button that does not (use_here true)
  bool operator==(const EntryCommandCard&) const = default;
};
// `word`: which of its words is taken here (config::TakenWord). `key_here`: keybindings.toml here has a key for its id. `local_here`: what
// local/commands.jsonc here does with its id (config::LocalCommandHere). `normalizer`: the browser's rule for a site, as for the adapter.
EntryCommandCard CardOfEntryCommand(const EntryShown& entry, const config::CommandWord& word, bool key_here, config::LocalCommand local_here, const config::SiteNormalizer& normalizer);
// The command that the card would write, as it is read; none when the others deleted it.
std::optional<config::CommandEntry> EntryCommandOf(const EntryShown& entry, const config::SiteNormalizer& normalizer);
// What config-status.json calls it, with nothing of its value: "appearance.tab_size", "rule.figma", "menu.work.ci".
std::string EntryStatusId(const EntryShown& entry);
// What a button of the question is for, for a person who hears it by itself: "For appearance.tab_size, peek.dim".
std::string EntryAnswerDescription(const std::vector<EntryShown>& asked);
// Everything else the card says of it, one line each. More than a few entries of one file with the same reason share a line.
std::vector<std::string> EntryLines(const EntryView& view);

// ---- The passes ----

inline constexpr int64_t kEntryLookEveryMillis = 30 * 1000;
inline constexpr int64_t kEntryLookSoonMillis = 1000;

class EntryHost {
 public:
  EntryHost(const crescent_crypto* crypto, EntryKept kept);  // for settings.toml
  // For the file of `adapter`. Its passes ask it for the name of the file and for EntryAdapter::Takes; the browser reads and writes with an adapter of its own. For the modes it is that of all of them (MakeModesAdapter).
  EntryHost(const crescent_crypto* crypto, EntryKept kept, std::unique_ptr<EntryAdapter> adapter);
  EntryHost(const EntryHost&) = delete;
  EntryHost& operator=(const EntryHost&) = delete;
  ~EntryHost();

  // Something may have changed, or it is time. While a pass runs, another follows it, and the one that runs is given up when it was begun in another place.
  EntryTask Look(const EntryPlace& place, int64_t now_ms);
  // The answers to the tasks, each to the last one given.
  EntryTask Answered(const std::string& answer, const EntryPlace& place, int64_t now_ms);
  EntryTask Read(EntryLook look, const EntryPlace& place, int64_t now_ms);
  EntryTask Written(EntryWritten written, const EntryPlace& place, int64_t now_ms);
  EntryTask Noted(EntryNoted noted, const EntryPlace& place, int64_t now_ms);
  // No answer came. Whatever the task did is in the notes or in the rows, and the next pass finds it there.
  void GiveUp();
  // The ground went, if only for a moment: the switch, the Hub, the link. What the person said to install (EntryAsksFirst) is not done after that, and is asked again.
  // Nor is what they said to send, when it was not sent yet.
  void ForgetPresses();
  // The pass that runs is given up: what still waits in a queue for it may not be done any more.
  bool cancelled() const { return busy() && cancelled_; }
  // Whether a pass runs that was begun in another place than this one. For a notice that comes often and mostly says nothing new: a Look for each would make a pass of each.
  bool BegunElsewhere(const EntryPlace& place) const { return busy() && !(place == pass_place_); }

  // The person's answer to the questions as they were shown: `asked` is what the button was drawn with. It holds for these versions and this write of the row and for nothing else. A question is
  // answered once: a press for one that is not open any more, or was answered (in another window), does nothing. `use_here`: nothing changes on this computer. To what arrived (kArrived) that is
  // "Leave it out", and it is not sent anywhere; that holds for the two versions, whoever wrote the row again.
  void Answer(const std::vector<EntryShown>& asked, bool use_here);

  bool busy() const { return stage_ != Stage::kIdle; }
  // After a kNone: how long until the next look; none: only when something changes.
  std::optional<int64_t> look_in() const { return look_in_; }
  const EntryKept& kept() const { return kept_; }
  // What another file's passes kept since (EntryHosts). Not while a pass runs.
  void SetKept(const EntryKept& kept) { kept_ = kept; }
  std::string file() const { return adapter_->FileName(); }
  const EntryView& view() const { return view_; }

 private:
  enum class Stage { kIdle, kStatus, kFlush, kKeys, kRead, kRows, kWrite, kNoteSend, kCommand, kNoteAnswer, kOffStatus, kOffRows };

  static bool Open(const EntryPlace& place) { return place.on && place.available && !place.held; }
  // The switch is on, the vault is there, and it is the one the config folder syncs with.
  bool Goes(const EntryPlace& place) const;
  EntryTask LookOff(const EntryPlace& place);
  EntryTask Ask(Stage stage, const std::string& action, const std::string& args);
  EntryTask ReadTask();
  EntryTask End(std::optional<int64_t> look_in);
  EntryTask Stuck();  // the pass found something that has to pass or be put right first, before there was a plan
  EntryTask OnStatus(const std::string& answer, const EntryPlace& place);
  EntryTask OnRows(const std::string& answer, int64_t now_ms);
  EntryTask OnCommand(const std::string& answer, const EntryPlace& place, int64_t now_ms);
  EntryTask Send(const EntryPlace& place, int64_t now_ms);
  EntryTask AfterCommand(const EntryPlace& place, int64_t now_ms);
  EntryTask Finish(int64_t now_ms);
  void Keep(const EntryNotes& notes);
  void KeepSaved(const EntryNotes& notes);  // after a write or a change: only ones that follow from the notes of the read
  std::string FolderShown() const;
  void Say(const std::string& notice);
  void ShowSteps(const std::vector<EntryStep>& steps, const EntryVault& vault);
  EntryShown* Shown(const std::string& key);
  void ShowDone(const EntryStep& step);
  // What the steps would write into each file, over what is in it now: how the retries know a write.
  std::map<std::string, std::string> WritesOf(const std::vector<EntryStep>& steps) const;
  std::string WriteProblems() const;
  std::string Unsettled() const;
  static bool ModesAreGone(const EntryPlanInput& input);

  const crescent_crypto* const crypto_;
  const std::unique_ptr<EntryAdapter> adapter_;
  EntryKept kept_;
  EntryView view_;
  RecordQuietTime quiet_;
  RecordRetries writes_, commands_;  // a write by the file's name (each mode has its own), a command by its key
  struct Pressed {
    EntryAnswer answer;
    std::string vault, folder;
    bool operator==(const Pressed&) const = default;
  };
  // By key, until a plan that knew them was saved. Of a kind that asks first (EntryAsksFirst): what was said to take or to leave is for one plan, however that ends; and what was said to send is
  // kept here until it is sent, and nowhere else, so that nothing is sent after the switch was off, or another run began.
  std::map<std::string, Pressed> answers_;
  int64_t questions_ = 0;                   // how many were asked in this run: the last id
  int64_t folder_looks_ = 0;                // how often in this run the folder or the notes were found to be others, or that could not be heard: part of the place of a question
  std::map<std::string, std::pair<std::string, std::string>> held_;  // changes that could not be written the last time: the record's version, and the reason. Said until the next trial
  // The same of what is asked first (EntryAsksFirst): said beside the question, which is open again. Only while it is, and both versions, the write of the row and the text of the file are what they were.
  struct Refusal {
    std::string here, record;
    int64_t record_seq = 0;
    std::string folder, file, reason;
  };
  std::map<std::string, Refusal> refused_;
  void Refuse(const EntryStep& step, const std::string& file, const std::string& reason);
  bool PressedFor(const EntryStep& step) const;  // the write of this step is what the person pressed for
  std::map<std::string, std::string> write_problems_;  // by file: said until it is written, or there is nothing to write into it any more

  // The pass.
  Stage stage_ = Stage::kIdle;
  bool again_ = false, cancelled_ = false;
  EntryPlace pass_place_;  // where it was begun
  std::optional<int64_t> look_in_;
  ConfigParty asked_, bound_;
  std::string device_;
  std::vector<std::string> row_keys_;
  EntryLook look_;
  EntryVaultSize size_;
  std::vector<EntryStep> steps_;  // what is carried out
  std::vector<EntryStep> sends_;
  std::map<std::string, Pressed> planned_answers_;  // the ones of answers_ that steps_ knew
  size_t next_ = 0;
  std::string attempt_;
  EntryCommandResult result_;
  bool away_ = false;      // the last command was refused because the Hub could not be reached or was busy, and none was taken since
  std::set<std::string> withheld_;  // the files whose write failed and was left out of this pass
  bool sent_ = false;      // a command was made in this pass, or something is asked again: the rows are looked at again soon
};

}  // namespace crescent::sync
