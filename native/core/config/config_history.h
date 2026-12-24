// Copyright 2026 Crescent Authors. MIT License.
// The history of the config folder (v0.2 step 8, row 8.8): every version of its text files, kept on this computer. What an undo does is in config_undo.h.
// Design: docs/plans/v0.2/step-8.md, sections 1 and 2. In the browser chromium/crescent/config_history.h is the one caller that writes.
//
//   <data folder>/config-history/              0700
//     objects/<sha256>                         0600, the bytes of one version of one file; the name is the hash, and is checked at every read
//     index.jsonl                              0600, one line for each change, oldest first
//   <data folder>/config-history.damaged-<time>    a store that could not be used, put aside: the last one, for as long as changes are kept
//   <data folder>/config-history.forgotten         a store that "Forget history" is removing. While it is there the removal is not finished
//   Both can have "-1" to "-99" after them, and carry a mark: a file that was written into the store BEFORE it got the name. Only a folder with its mark is ever removed, then with
//   everything in it, and an empty one. Anything else with such a name is left, and `HistoryRecorded::left_alone` names it.
//
//   {"at":1790000000,"files":[{"after":V,"before":V,"path":"settings.toml"}],"n":12,"source":"settings","v":1}
//   {"at":...,"files":[{"after":V,"path":...}],"folder":"/home/me/.config/crescent","n":11,"source":"base","v":1}
//
// V is null (there was no file), "<sha256>", {"held":"secret"} (also "binary", "size", "link"), or {"mod":"<stamp>"}. The first line is a base: every file as it was. `n` goes
// up by one with each line. The state after n is the last base at or before n and the lines after it. A line that does not follow from the ones before it is damage.
//
// THE PROMISES
//   * The config folder is only ever read here. Nothing in it is written, renamed or removed, and no link in it is followed, but for the config folder itself.
//   * A file that looks like it holds a secret leaves no bytes and no hash, not even in a temporary file: it is judged in memory before anything is hashed or written.
//     The versions it had before and has afterwards are kept or held each for itself. A NAME that looks like it holds a secret is written nowhere, in no form: the file is left
//     out, and the answer says how many were. If the path of the config folder is such a name, nothing is recorded, for a base has to say which folder it is of.
//     THE SCAN KNOWS SHAPES AND NOT MEANING (secret_scan.h): tokens of known makers, keys, passwords in addresses, long random texts, and a quoted text of any length for a name that says it
//     is a password, a passphrase, a secret, a token or an API key. A secret that looks like any other text is kept like any other text. "Forget history" is there for that.
//   * What could not be read is not "gone": the file keeps its last known version, and the result names it. A mod of which a part could not be read likewise. Likewise a version in the store: one that cannot be read now stays.
//   * A stop after any step, and a power failure, leave a store that opens again. Versions are written and flushed before the line that names them, a line is added at the end, and a
//     shorter index is put in place by one rename. A version goes only after the disk said that it has the index that does not name it. The worst that a stop leaves is a change that
//     is recorded at the next look, with the source "while closed". Or it was replaced by then: a version that was written to the store and never got its line is not recorded, was
//     never said to be, and goes with the next sweep.
//   * A line is only ever added to the very file that was read, with the length and the times it had then. If another process wrote it meanwhile, it is read again. That is a net and no
//     lock: what such a process writes between that look and the write that follows it is lost. There is one recorder at a time (below).
//   * No failure here is a reason not to take in a config file. Every answer says what went wrong in words. Nothing throws, and nothing waits for another program.
//
// WHO CALLS WHAT
//   Reading (the CLI, Settings, the crash note): ReadHistory, ReadHistoryVersion, LookAtConfigFolder, and PlanUndo of config_undo.h. They write nothing and may run in another
//   process while the browser records and prunes. A version that was pruned in between is "not kept any more".
//
//   Writing: HistoryRecorder, and only the browser, on the config service's file sequence, in a run that is not in safe mode. One recorder at a time for a data folder; one after
//   another is fine. Who makes one holds the lock of the data folder first (fs::Folder::TryLock) and for as long as it lives.
//     1. At a start: Record(kStart), as the first task of the file sequence, before the first read of the files. The migrations run before that, on another thread that cannot wait for a
//        look: they hand over the texts of the files they changed, from before and after. The ones from before go with Record(kStart, now, texts), and the ones from after are noted
//        (kUpdate) and recorded right after it. (Or Record(kStart) before the migrations and Record(kAfterMigrations) after them, where a wait does no harm.) The very first look writes
//        every file once: 0.4 s for 1,000 small files and 2 s for 5,000, measured on a laptop's SSD. A look at 1,000 files of which none changed takes 8 ms.
//     2. At the end of each Reload and ReloadAfterChange: Record(kReload), after what was read was published. Its answer must not hold anything back.
//     3. Whoever writes a file of the config folder for the person calls NoteWrite with the very bytes, on the file sequence: right after the write and before anything reloads, so that
//        nothing is hashed between its last look at the file and its rename. A writer elsewhere (the SuperBoost
//        switch, code trust) posts it there before it starts to write: tasks of one sequence run in order, so it is there before the reload that sees the write. The note is for that
//        version and no other: an edit that comes in between or after is "a file edit". What nobody noted is one too. A note whose write was not made is taken back with DropNote. One
//        that is forgotten ends by itself after kHistoryNoteSeconds.
//     4. "Forget history": Forget. One that was stopped is ended by the next Record, before that looks at the config folder at all.
//   `crescent config restore` (row 8.9) may write too, when it is certain that no browser runs with this data folder: it is then the one recorder.
//   Flushing is done here. A caller has nothing to flush, and nothing to do at a quit.
//
// Not kept, and so not undone: local/themed.toml (it is no known file), mods (their name only), a file's permission bits.
// POSIX only, like the file layer. C++20, standard library only, no exceptions.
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

#include "native/core/fs/fs.h"

namespace crescent::config {

// ---- Names and bounds ----

inline constexpr char kHistoryFolderName[] = "config-history";
inline constexpr char kHistoryIndexName[] = "index.jsonl";
inline constexpr char kHistoryObjectsName[] = "objects";
inline constexpr char kHistoryDamagedPrefix[] = "config-history.damaged-";  // and the time
inline constexpr char kHistoryAsideMark[] = "put-aside-by-crescent";     // the mark of a store that was damaged
inline constexpr char kHistoryForgetMark[] = "forgotten-by-crescent";    // and of one that "Forget history" removes. In config-history itself: it was stopped before the rename
inline constexpr char kHistoryMarkText[] = "Crescent put this folder here, and will remove it with everything in it.\n";  // what both files hold
inline constexpr size_t kMaxHistoryFileBytes = 512u * 1024u;                // a larger file is held
inline constexpr size_t kMaxHistoryLineBytes = 8u * 1024u * 1024u;
inline constexpr size_t kMaxHistoryPathBytes = 512;
inline constexpr int64_t kHistoryNoteSeconds = 300;
// The largest number that a change can have: what canonical JSON holds, less one. Everything that reads or gives numbers goes by this one.
inline constexpr uint64_t kMaxHistoryNumber = 9007199254740990;

// The bounds of one store. A test makes them small; everything else takes them as they are.
struct HistoryLimits {
  int64_t days = 90;                                  // older changes go
  size_t kept_changes = 20;                           // the newest, which stay however old they are
  uint64_t object_bytes = 64ull * 1024 * 1024;        // all versions together; also the newest changes go for this
  size_t index_bytes = 16u * 1024u * 1024u;           // the index, likewise
  size_t spare_index_bytes = kMaxHistoryLineBytes;    // how far over that it may get until it is made shorter; beyond, nothing is added
  uint64_t look_bytes = 32ull * 1024 * 1024;          // the files of one look together: the ones after that are held as too large
  size_t files = 5000;                                // the files of one look: the ones after that are not looked at
  size_t entries = 20000;                             // every name of a folder that is looked at
};

// ---- What a file was ----

enum class HistoryHeld { kSecret, kBinary, kSize, kLink };  // kBinary: not UTF-8 text, or with a NUL. kLink: a link, a file with a second name, or no file
const char* HistoryHeldText(HistoryHeld held);              // "it looks like it holds a secret"

struct HistoryVersion {
  enum class Kind {
    kAbsent,  // there was no file
    kKept,    // `id` is the SHA-256 of its bytes
    kHeld,    // there was a file, and nothing of it is kept, for the reason `held`. Two held versions that are equal may be different texts
    kMod,     // a folder of mods/: `id` is its stamp (mods_stamp.h), which says that something in it changed, and not what
  };
  Kind kind = Kind::kAbsent;
  HistoryHeld held = HistoryHeld::kSecret;  // kHeld only
  std::string id;
  bool operator==(const HistoryVersion& other) const;

  static HistoryVersion Kept(std::string hash);
  static HistoryVersion Held(HistoryHeld why);
  static HistoryVersion Mod(std::string stamp);
};

// Path (relative to the config folder, "/" separated) to version. A path that is not in it had no file; it never holds kAbsent.
using HistoryState = std::map<std::string, HistoryVersion, std::less<>>;

// Whether `path` is one that the history keeps: a known file, one of them in local/, or a file below themes/, themed/ (not out/), modes/, pages/, superboosts/, hooks/ or
// scripts/, with no hidden part, no backup name and nothing that leads elsewhere.
bool IsHistoryPath(std::string_view path);

// ---- One look at the config folder ----

struct HistoryLook {
  HistoryLook();
  HistoryLook(const HistoryLook&);
  HistoryLook(HistoryLook&&) noexcept;
  HistoryLook& operator=(const HistoryLook&);
  HistoryLook& operator=(HistoryLook&&) noexcept;
  ~HistoryLook();

  enum class Folder { kThere, kMissing, kFailed };
  Folder folder = Folder::kFailed;
  std::string why;     // for kFailed
  HistoryState files;  // everything that is there and could be looked at
  // What is there and could not be looked at, and why: a file, or a folder with everything in it. Nothing is known of these, least of all that they are gone.
  std::map<std::string, std::string, std::less<>> unknown;
  size_t left_out = 0;  // files and folders whose name looks like it holds a secret. No more is said of them
  std::optional<fs::Identity> identity;  // which folder it was, for kThere
  // Whether `path`, or a folder above it, is in `unknown`. The reason, or null.
  const std::string* WhyUnknown(std::string_view path) const;
};
// Reads the files as they are now and hashes them in memory. Writes nothing.
HistoryLook LookAtConfigFolder(const std::string& config_folder, const HistoryLimits& limits = HistoryLimits());
// The same for one file at the top of the open folder `root`, or in local/.
HistoryLook LookAtConfigFile(const fs::Folder& root, const std::string& path);

// ---- The changes ----

enum class HistorySource { kFileEdit, kWhileClosed, kSettings, kSync, kApproval, kUpdate, kUndo, kSharedFile };
const char* HistorySourceName(HistorySource source);  // as in the index and in --json: "edit", "closed", "settings", "sync", "approval", "update", "undo", "shared-file"
const char* HistorySourceText(HistorySource source);  // "a file edit", "while Crescent was closed", "Settings", "sync", "approval", "update", "undo", "shared file"

struct HistoryFile {
  std::string path;
  HistoryVersion before;  // kAbsent in a base, where it says nothing
  HistoryVersion after;
  bool operator==(const HistoryFile&) const = default;
};

struct HistoryLine {
  HistoryLine();
  HistoryLine(const HistoryLine&);
  HistoryLine(HistoryLine&&) noexcept;
  HistoryLine& operator=(const HistoryLine&);
  HistoryLine& operator=(HistoryLine&&) noexcept;
  ~HistoryLine();

  uint64_t n = 0;
  int64_t at = 0;       // seconds since 1970, by the clock of that moment
  bool base = false;    // no change: every file as it was. `source` says nothing then
  std::string folder;   // a base: the config folder (fs::DisplayName of its path)
  HistorySource source = HistorySource::kFileEdit;
  std::vector<HistoryFile> files;  // by path
};

class HistoryIndex {
 public:
  HistoryIndex();
  explicit HistoryIndex(std::vector<HistoryLine> lines);  // lines that ParseHistoryIndex took
  HistoryIndex(const HistoryIndex&);
  HistoryIndex(HistoryIndex&&) noexcept;
  HistoryIndex& operator=(const HistoryIndex&);
  HistoryIndex& operator=(HistoryIndex&&) noexcept;
  ~HistoryIndex();

  const std::vector<HistoryLine>& lines() const { return lines_; }
  uint64_t last_n() const { return lines_.empty() ? 0 : lines_.back().n; }
  std::string folder() const;  // the config folder of the newest lines
  // The change `n`; null for a base, for one that is not kept any more and for one that never was.
  const HistoryLine* Change(uint64_t n) const;
  // Every file after line `n`. None when no line says so.
  std::optional<HistoryState> StateAfter(uint64_t n) const;
  // Whether `n` was made in the config folder of the newest lines.
  bool InNewestFolder(uint64_t n) const;

 private:
  std::vector<HistoryLine> lines_;
};

// The text of one line, with its newline. Empty when it cannot be written (a path that is not UTF-8).
std::string FormatHistoryLine(const HistoryLine& line);

struct HistoryParse {
  HistoryParse();
  HistoryParse(HistoryParse&&) noexcept;
  HistoryParse& operator=(HistoryParse&&) noexcept;
  ~HistoryParse();

  enum class Status {
    kOk,
    kDamaged,  // a line other than the last is no line, or does not follow; or there is no good line at all
    kNewer,    // a later version of Crescent wrote it: it is not damaged, and is not to be touched
  };
  Status status = Status::kDamaged;
  std::string why;
  HistoryIndex index;        // kOk
  size_t good_bytes = 0;     // kOk: where the last good line ends. What is after it is a last line that did not get whole on the disk
  uint64_t highest_n = 0;    // the highest number that any line says, also of a damaged index
};
HistoryParse ParseHistoryIndex(std::string_view text);

// ---- Reading the store ----

struct HistoryRead {
  HistoryRead();
  HistoryRead(HistoryRead&&) noexcept;
  HistoryRead& operator=(HistoryRead&&) noexcept;
  ~HistoryRead();

  enum class Status {
    kOk,
    kNone,     // nothing was recorded yet
    kDamaged,  // the browser puts it aside at its next start
    kNewer,
    kFailed,  // it could not be read
  };
  Status status = Status::kFailed;
  std::string why;  // when not kOk, a sentence
  HistoryIndex index;
};
HistoryRead ReadHistory(const std::string& data_folder);

struct HistoryText {
  enum class Status {
    kOk,
    kNoFile,   // `version` is kAbsent: there was no such file
    kNotKept,  // held, a mod, pruned, or not the bytes that its name says
    kFailed,   // it could not be read
  };
  Status status = Status::kFailed;
  std::string text;
  std::string why;
};
// The bytes of a version, which are what its hash says or are not given.
HistoryText ReadHistoryVersion(const std::string& data_folder, const HistoryVersion& version);

// ---- Recording ----

enum class HistoryMoment {
  kStart,            // before the migrations: what differs happened while Crescent was closed
  kAfterMigrations,  // what differs is the update's
  kReload,           // what nobody named is a file edit
};

struct HistoryRecorded {
  HistoryRecorded();
  HistoryRecorded(HistoryRecorded&&) noexcept;
  HistoryRecorded& operator=(HistoryRecorded&&) noexcept;
  ~HistoryRecorded();

  // Everything that could be looked at is in the history now. False: "Changes are not being recorded", with `why`; the next call tries again.
  bool recorded = false;
  std::string why;
  std::vector<uint64_t> changes;  // the numbers of the new changes, one for each source
  bool new_base = false;          // the history starts here (the first time, another config folder, after damage, after Forget)
  std::string damaged;            // not empty: the store was damaged, and is kept under this name in the data folder. It is said
                                  // once, by the call that found it: the caller keeps it for Settings
  size_t not_looked_at = 0;       // files and folders of which nothing is known now
  std::vector<std::string> not_looked_at_lines;  // the first 20 of them: "themes/x: Permission denied"
  size_t names_left_out = 0;      // files and folders that are not recorded, because their name looks like it holds a secret: "3 files are left out"
  std::string not_pruned;         // not empty: everything is recorded, and old versions that should be gone are still there, with why
  std::vector<std::string> left_alone;  // names in the data folder that only a store of ours to be removed should have, of things without our mark: they are left as they are
  std::string not_forgotten;      // not empty: "Forget history" was begun and could not be ended, with why; or that cannot be told now. Also when nothing is recorded,
                                  // or there is no config folder. A store that has the mark and cannot be renamed is not written into: `recorded` is false then
};

// Texts of files by path, relative to the config folder.
using HistoryTexts = std::map<std::string, std::string, std::less<>>;

// Seconds that only go up, from any beginning.
using HistoryClock = std::function<int64_t()>;

class HistoryRecorder {
 public:
  // `clock` is for the age of notes; none: the steady clock of the system.
  HistoryRecorder(std::string data_folder, std::string config_folder, const HistoryLimits& limits = HistoryLimits(), HistoryClock clock = HistoryClock());
  HistoryRecorder(const HistoryRecorder&) = delete;
  HistoryRecorder& operator=(const HistoryRecorder&) = delete;
  ~HistoryRecorder();

  // Looks at the config folder and adds what changed since the last line. `now` is in seconds since 1970. A config folder that is not there changes nothing.
  // `were`: files that were changed already since the moment that is recorded, by path, with their texts of then. These count and not what is there now, which is for the next Record.
  HistoryRecorded Record(HistoryMoment moment, int64_t now, const HistoryTexts& were = HistoryTexts());

  // `source` is about to write `bytes` to the file `path`, or to remove it (none). The change to exactly that is then its own, within kHistoryNoteSeconds, and no other change is.
  // (Of a text that is not kept, because of a secret say, there is no hash: there the reason and the size have to be the same.)
  void NoteWrite(std::string_view path, const std::optional<std::string>& bytes, HistorySource source);
  // `source` has just put a mod in place, changed it or removed it: mods/<id> as it is now. One that cannot be looked at gets no note.
  void NoteMod(std::string_view id, HistorySource source);
  // Takes the last note of `path` back.
  void DropNote(std::string_view path);

  // Removes every kept version, also the ones of a store that was put aside, and starts again from the files as they are. `forgotten` false: some of it is still there, and
  // `recorded.why` says why. Once it was begun the next Record ends it, also after a stop. The numbers go on, in this run.
  struct Forgotten {
    bool forgotten = false;
    HistoryRecorded recorded;
  };
  Forgotten Forget(int64_t now);

 private:
  struct Note {
    std::string path;
    HistoryVersion version;  // what the write makes of it
    uint64_t size;
    HistorySource source;
    int64_t at;  // by clock_
  };
  struct Seen {
    fs::EntryStat stat;
    HistoryVersion version;
    uint64_t size;
  };
  using Cache = std::map<std::string, Seen, std::less<>>;

  bool RecordOnce(HistoryMoment moment, int64_t now, const HistoryTexts& were, HistoryRecorded* result);
  bool OpenStore(std::string* why);
  bool FlushNames(std::string* why);
  bool LoadIndex(int64_t now, HistoryRecorded* result);
  bool PutAside(int64_t now, HistoryRecorded* result);
  void Adopt(const HistoryIndex& index);
  std::string PutObject(const std::string& hash, const std::string& bytes, std::vector<std::string>* made);
  std::string ReplaceIndex(const std::vector<HistoryLine>& lines, const std::optional<std::string>& old_text);
  bool MustShorten(int64_t now) const;
  std::string Shorten(int64_t now);
  void Sweep(const std::vector<HistoryLine>& lines);
  int RenameFreely(const std::string& from, const std::string& name, std::string* now_called);
  std::string RemoveDamaged(std::optional<int64_t> older_than, int64_t now, const std::string& except);
  std::string FinishForget(int64_t now);
  std::optional<size_t> NoteOf(const std::string& path, const HistoryVersion& version, uint64_t size) const;

  const std::string data_folder_;
  const std::string config_folder_;
  const std::string shown_folder_;  // as a base has it
  const HistoryLimits limits_;
  HistoryClock clock_;

  fs::Folder data_;
  fs::Folder store_;
  fs::Folder objects_;

  // What the index on the disk says, while it is the file that `index_stat_` describes.
  bool loaded_ = false;
  fs::EntryStat index_stat_;
  bool has_index_ = false;
  HistoryState state_;
  std::string folder_;
  uint64_t last_n_ = 0;
  size_t good_bytes_ = 0;
  size_t changes_ = 0;
  int64_t oldest_at_ = 0;  // the earliest time that a change says
  uint64_t object_bytes_ = 0;

  bool names_flushed_ = false;       // the disk has the name of the index that is there now
  bool replaced_ = false;            // this look put a good version in the place of a damaged one
  bool looked_for_damaged_ = false;
  bool forgets_done_ = false;        // no Forget is waiting to be finished
  bool store_is_going_ = false;      // the store has the mark of a Forget, or that cannot be told, and it could not get its other name
  std::set<std::string> not_ours_;   // for left_alone
  bool to_sweep_ = false;            // versions that no line names are still there
  std::string not_swept_;            // and why
  Cache cache_;  // what the last look that was recorded saw
  std::vector<Note> notes_;
};

}  // namespace crescent::config
