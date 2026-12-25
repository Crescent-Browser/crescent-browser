// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/theme_sync_host.h"

#include <algorithm>
#include <map>
#include <optional>
#include <utility>

#include "base/files/important_file_writer.h"
#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/location.h"
#include "base/rand_util.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/values.h"
#include "build/build_config.h"
#include "crescent/read_regular_file.h"
#include "crescent/theme_files.h"
#include "crescent/theme_sync_files.h"
#include <native/core/sync/providers/openssl_crypto.h>

#if BUILDFLAG(IS_POSIX)
#include <native/core/fs/fs.h>
#include "crescent/config_history.h"
#endif

namespace crescent {

struct ThemeSyncPass {
  int run = 0;
  // What the file sequence is given.
  base::FilePath config_folder;
  base::FilePath defaults_folder;
  base::FilePath memory_file;
  std::string vault;
  std::string device;
  std::string records;
  std::set<std::string> confirm;
  bool refuse = false;
  int64_t now_ms = 0;
  scoped_refptr<base::RefCountedData<std::atomic<bool>>> cancel;  // set by the UI sequence: nothing more is written
  sync::ThemeStandings before;
  // Taken from the host and given back.
  sync::ThemeMemory memory;
  sync::ThemeMemory saved;
  bool loaded = false;
  sync::ThemeQuietTime quiet;
  sync::ThemeRetries retries;
  base::Time began;
  int offs = 0;                 // how often sync had been seen off when the pass was made
  bool turn_off_first = false;  // it was off since the last pass
  bool turn_off_after = false;  // it was off while this one ran
  bool may_write = false;       // switching off: an interrupted take may be put back (never on a pause)
  bool hold = false;            // the host was disarmed when the pass began: every remembered theme is held (HoldRemembered)
  int epoch = 0;                // the host's count of disarmings when the pass began
  bool off_saved = false;       // turning off: the notes were saved as off, or read as off already
  // What reading the memory gave (LoadMemory): the link gate adopts an owner from it.
  sync::MemoryRead memory_read;
  bool memory_error = false;
  // The themes folder's marker could not be read, or could not be checked or written when the notes needed it: the pass saves no notes (NotesStay), whatever it holds in
  // memory, and nothing (a switch-off included) was applied.
  bool folder_unknown = false;
  bool finished = false;  // every command was tried
  bool all_sent = true;   // and each one was taken
  // What the pass did.
  bool planned = false;
  sync::ThemeStandings standings;
  std::vector<sync::ThemeStep> commands;
  size_t next = 0;
  sync::ThemeBase base_before;
  // The marker was renewed, and the notes saved with it, before this pass's first change to a file in the themes folder (MarkerFirst). Every save of the notes after it carries
  // that marker, so a copy of the folder made before the pass (the generation before) is always one that has changed.
  bool marker_first = false;
  bool marker_written = false;  // MarkerFirst wrote the marker, and has not yet saved the notes with it
  // Takes FinishTakes found to belong to another themes folder: dropped from the notes only once the pass has a usable snapshot (PlanOnFiles), so a pass that ends before it saves
  // nothing erased.
  std::vector<std::string> takes_elsewhere;
  bool off_kept = false;                    // the switch-off was not applied to the notes: a take is still recorded (TurnOffAfter)
  std::optional<sync::ThemeMarker> marker;  // the one in the themes folder
  bool marker_read = false;                 // `marker` is what the plan read from the folder (before that the pass has not looked)
  bool wrote = false;
  bool sent = false;
  std::optional<int64_t> due_ms;
  std::string problem;
};

namespace {

constexpr size_t kMaxMemoryBytes = 1024 * 1024;
constexpr char kFolderProblem[] = "Themes aren't synced: the themes folder is a link, or can't be read.";
constexpr char kTakeProblem[] = "Themes aren't synced: a theme that was being updated could not be put back in order.";
constexpr char kMemoryProblem[] = "Themes aren't synced: this computer can't save its sync notes.";
constexpr char kMemoryUnreadableProblem[] = "Themes aren't synced: this computer can't read its sync notes.";
constexpr char kLinkProblem[] = "Themes aren't synced: this computer can't save which account its themes sync with.";

std::string FreshId() { return base::ToLowerASCII(base::HexEncode(base::RandBytesAsVector(16))); }

// Reads the notes file with the three answers of native/core/fs (the same ones read_regular_file.h gives; the file layer is the one tests make fail on purpose). Only
// kAbsent is "not there": ENOENT or ENOTDIR and nothing else.
ReadOutcome ReadNotes(const base::FilePath& file, std::string* text) {
#if BUILDFLAG(IS_POSIX)
  switch (fs::ReadRegularFile(file.value(), kMaxMemoryBytes, text)) {
    case fs::ReadOutcome::kOk:
      return ReadOutcome::kOk;
    case fs::ReadOutcome::kAbsent:
      return ReadOutcome::kAbsent;
    case fs::ReadOutcome::kNotRegular:
      return ReadOutcome::kNotRegular;
    case fs::ReadOutcome::kTooLarge:
      return ReadOutcome::kTooLarge;
    case fs::ReadOutcome::kFailed:
      return ReadOutcome::kFailed;
  }
  return ReadOutcome::kFailed;
#else
  return ReadRegularFile(file, kMaxMemoryBytes, text);
#endif
}

// The notes: absent is none (and what is read from the disk is what the disk has: nothing); a regular file that is a whole memory is that; a file that is there and is not a
// whole memory, and every error (a file that cannot be opened or read, a folder or a link to one in its place, one too large), end the pass with a problem that writes nothing:
// the next SaveMemory would write a new file over one that only failed to be read.
void LoadMemory(ThemeSyncPass* pass) {
  if (pass->loaded) return;
  std::string text;
  const ReadOutcome outcome = ReadNotes(pass->memory_file, &text);
  pass->memory_read = sync::MemoryRead();
  pass->memory_error = false;
  if (outcome == ReadOutcome::kOk) {
    pass->memory_read.kind = sync::MemoryRead::Kind::kPresent;
    if (sync::ReadThemeMemory(text, &pass->memory)) {
      pass->memory_read.vault = pass->memory.vault;
    } else {
      // Anything but a whole memory is none to the pass, which deletes nothing. For the link gate it is an error as a whole: a vault named in a memory with another
      // field wrong is not evidence of anything, and the pause does not write over it.
      pass->memory_read.kind = sync::MemoryRead::Kind::kError;
      pass->memory_read.vault.clear();
      pass->memory_error = true;
    }
  } else if (outcome == ReadOutcome::kAbsent) {
    pass->memory = sync::ThemeMemory();  // what is read from disk is what the disk has: nothing
  } else {
    // An error is not "absent": the link gate must not adopt over it, a pause must not write over it, and the pass ends with a problem (PlanOnFiles).
    pass->memory_read.kind = sync::MemoryRead::Kind::kError;
    pass->memory_error = true;
  }
  pass->saved = pass->memory;
  pass->loaded = true;
}

// The party changed while the pass was on its way: it writes nothing more.
bool Cancelled(const ThemeSyncPass& pass) { return pass.cancel && pass.cancel->data.load(); }

// The pass saves no notes, on any path (the final save, the one before the plan is run, the record of a command the vault took, the abandon): its notes could not be read
// (what it holds is the host's older copy, or nothing), or its themes folder could not be told (the marker was unreadable, or could not be checked or written when the
// notes needed one), and what it holds in memory (a base cleared for another vault, marks that forbid deleting) was made on that guess. A later pass makes it again from
// what is there.
bool NotesStay(const ThemeSyncPass& pass) { return pass.memory_error || pass.folder_unknown; }

// Writes the notes as they are, with no question asked. Two callers only: MarkerFirst (it is the renewal itself) and RecordSentOnFiles (see there); every other save goes through
// SaveMemory. `even_if_cancelled`: the record of writes that were made (a cancelled pass writes nothing more, but what it wrote is remembered).
bool WriteMemory(ThemeSyncPass* pass, bool even_if_cancelled) {
  // A pass whose notes could not be read holds only a copy the host took earlier (or nothing): whatever it changed meanwhile, writing it would put an older or an empty
  // memory over the notes on disk, which only failed to be read. Never, in any path. The same for a pass that could not tell its themes folder (NotesStay).
  if (NotesStay(*pass)) return false;
  if (!even_if_cancelled && Cancelled(*pass)) return false;
  if (!sync::ThemeMemoryNeedsSaving(pass->saved, pass->memory)) return true;
  const std::string text = sync::WriteThemeMemory(pass->memory);
  if (text.empty() || !base::ImportantFileWriter::WriteFileAtomically(pass->memory_file, text)) return false;
  pass->saved = pass->memory;
  return true;
}

bool MarkerFirst(ThemeSyncPass* pass, const std::optional<sync::ThemeMarker>& expected);

// Whether a theme came or went, or its version changed. Its right to delete is not counted: that is held or let go by the notes alone, and no copy of the folder is judged by it
// (what a restored copy must not be taken for is a folder at the base's versions).
bool BaseVersionsMoved(const sync::ThemeBase& before, const sync::ThemeBase& after) {
  if (before.size() != after.size()) return true;
  for (const auto& [id, entry] : before) {
    const auto now = after.find(id);
    if (now == after.end() || now->second.hash != entry.hash) return true;
  }
  return false;
}

// The place the notes are written from. A base (its themes and their versions) that is not the one last read from or written to the disk (`saved`) is not written unless the marker has been renewed for it: in
// this pass before its first change to a file (MarkerFirst), or since the last save (the notes carry a marker the disk's do not). Otherwise the marker is renewed first, the same
// way (MarkerFirst), and the notes are saved with it; if that cannot be done nothing is saved. A base can move with no file written and no command acknowledged (both computers
// hold the same version: the plan's kNone step), and a pass cut short after that must not leave the new base at the old marker. An empty base has nothing to protect. A folder
// that holds another marker than the one the plan read is not stamped: the notes keep the marker they have, which that folder does not match, and the next pass reads it as another
// folder (its base is forgotten).
bool SaveMemory(ThemeSyncPass* pass, bool even_if_cancelled = false) {
  if (NotesStay(*pass)) return false;
  if (!even_if_cancelled && Cancelled(*pass)) return false;
  if (!pass->marker_first && !pass->memory.base.empty() && pass->memory.marker == pass->saved.marker && BaseVersionsMoved(pass->saved.base, pass->memory.base)) {
    // A pass that has not planned yet (a base bound or held before the plan) has read no marker, and takes the one there is.
    const ThemeMarkerRead now = ReadThemeMarker(pass->config_folder);
    const std::optional<sync::ThemeMarker> expected = pass->marker_read ? pass->marker : now.Found();
    const bool replaced = now.kind != ThemeMarkerRead::Kind::kError && now.Found() != expected;
    if (!replaced && !MarkerFirst(pass, expected)) return false;
  }
  return WriteMemory(pass, even_if_cancelled);
}

// Deletions are disarmed: no remembered theme may delete anything, here or in the vault, until it is in step again. What the person answered by now (this pass's or an
// earlier pass's yes) is not held, and a question already asked stays asked: the theme is not deleted until it is answered.
void HoldRemembered(sync::ThemeMemory* memory, const std::set<std::string>& answered) {
  for (auto& [id, entry] : memory->base) {
    if (entry.mass_held || memory->confirmed.count(id) || answered.count(id)) continue;
    entry.no_delete = true;
  }
}

// The marker is renewed before the pass makes its first change to a file in the themes folder (a download, a take, a removal, the put-back of an interrupted take), and the notes
// are saved with it at once, with the base as it is and what the pass records for the change (a take's or a download's record). From then on every save of the notes in this pass
// carries the new marker, so a copy of the folder from before the pass (one generation older) is always a folder that has changed: its base is forgotten, and nothing in it is
// taken for a local edit, whatever the notes hold when the pass ends or is cut short. `expected`: the marker the pass has read from the folder (none: the folder has none); a
// folder that holds another by now is not stamped.
// Only while something is remembered (a first sync into a folder with nothing remembered has no base to hold a copy of the folder to: RenewMarker makes its marker after the
// writes, as before), and once per pass. The marker is written before the notes: a crash between the two leaves a marker ahead of the notes, which is harmless. False when the
// marker could not be checked or written (the pass says so and saves nothing more, NotesStay), or the notes could not be saved (as with any write that cannot be recorded: the
// problem is the notes'): nothing was changed, and the caller changes nothing. A pass that is cancelled is not asked about it here: its callers look before they call.
bool MarkerFirst(ThemeSyncPass* pass, const std::optional<sync::ThemeMarker>& expected) {
  if (pass->marker_first || pass->memory.base.empty()) return true;
  if (NotesStay(*pass)) return false;
  if (!pass->marker_written) {
    const ThemeMarkerRead now = ReadThemeMarker(pass->config_folder);
    const sync::ThemeMarker next = sync::NextThemeMarker(pass->memory, expected, FreshId());
    if (now.kind == ThemeMarkerRead::Kind::kError || now.Found() != expected || !WriteThemeMarker(pass->config_folder, next)) {
      pass->folder_unknown = true;
      pass->problem = kFolderProblem;
      return false;
    }
    pass->memory.marker = next;
    pass->marker = next;
    pass->marker_written = true;
  }
  // The marker is in the folder; the notes carry it from here on. If they cannot be saved nothing is changed (the marker is ahead of the notes, which is harmless), and the change is
  // tried again as any write that failed is; the notes are not saved by anything else meanwhile either.
  if (!WriteMemory(pass, /*even_if_cancelled=*/true)) {
    pass->problem = kMemoryProblem;
    return false;
  }
  pass->marker_first = true;
  return true;
}

// Renews the marker that goes with the notes, when the pass changed which themes are remembered or their versions (the marker is what tells the next pass that the folder is
// the one the notes were made with: a base in a folder with none is forgotten). That is for a pass whose changes did not begin with a change to a file (an edit sent, or a first
// sync into a folder with nothing remembered): one that did has renewed it already (MarkerFirst). The marker is renewed only if the folder still has the one the plan read; one
// that is another (a folder put in place of this one) is not stamped, and the notes are saved as they are, which the next pass reads as a folder that was replaced. False when the
// marker could not be checked, or could not be written: the notes then must not be saved with a base that needs it, so the pass says so and saves nothing more (NotesStay).
bool RenewMarker(ThemeSyncPass* pass) {
  // Already renewed, and the notes saved with it, before the pass's first change to a file (MarkerFirst): every save since carries that marker.
  if (pass->marker_first) return true;
  if (!pass->planned || !sync::ThemeBaseMoved(pass->base_before, pass->memory.base)) return true;
  const ThemeMarkerRead now = ReadThemeMarker(pass->config_folder);
  bool renewed = now.kind != ThemeMarkerRead::Kind::kError;
  if (renewed && now.Found() == pass->marker) {
    const sync::ThemeMarker next = sync::NextThemeMarker(pass->memory, pass->marker, FreshId());
    renewed = WriteThemeMarker(pass->config_folder, next);
    if (renewed) {
      pass->memory.marker = next;
      pass->marker = next;
    }
  }
  if (!renewed) {
    pass->folder_unknown = true;
    pass->problem = kFolderProblem;
  }
  return renewed;
}

// The record of what a pass has done (local writes, commands the vault acknowledged): the marker that goes with the changed memory, then the memory. Cancelling a pass stops
// further actions, never the record of those already done, so this is written whether or not the flag is set. The marker is renewed only if the folder still has the one the
// plan read (a folder put in its place is not stamped).
void RecordProgress(ThemeSyncPass* pass) {
  if (NotesStay(*pass)) return;  // the notes were not read, or the folder could not be told: no marker is renewed for them and nothing is written
  if (!RenewMarker(pass)) return;
  pass->base_before = pass->memory.base;
  if (!SaveMemory(pass, /*even_if_cancelled=*/true)) pass->problem = kMemoryProblem;
}

// What the pass wrote is remembered before the task returns, whether or not the pass is found stale afterwards.
std::unique_ptr<ThemeSyncPass> RecordWrites(std::unique_ptr<ThemeSyncPass> pass) {
  if (pass->wrote) RecordProgress(pass.get());
  return pass;
}

// A command the vault acknowledged is saved in the notes at once, from a copy of the pass, on the file sequence ahead of anything a later pass does there: a pass that is then
// abandoned, cancelled or given up for time loses none of it. Only the notes are written: their marker stays the one in the folder, so the two still agree, and the pass that
// completes renews the marker in its final save as before.
std::unique_ptr<ThemeSyncPass> RecordSentOnFiles(std::unique_ptr<ThemeSyncPass> pass) {
  if (NotesStay(*pass)) return pass;
  // Not through SaveMemory: this is a copy of the pass, and a marker renewed here would be unknown to the pass that goes on (its own saves would then find the folder holding a marker
  // it did not write). The marker that goes with the acknowledged base is renewed by the pass that completes (RenewMarker), by the one that is abandoned (RecordAbandonedOnFiles),
  // and by the save of a pass that was cancelled (SaveMemory).
  if (!WriteMemory(pass.get(), /*even_if_cancelled=*/true)) pass->problem = kMemoryProblem;
  return pass;
}

// Applies a switch-off that came while the pass ran, to the notes it saves. Not while a take is recorded: it is finished first (TurnOffOnFiles), and notes saved as off with a
// half-replaced theme still recorded would be left that way. The switch-off is then not applied here (`off_kept`), and the next look (the host sees it off) applies it.
void TurnOffAfter(ThemeSyncPass* pass) {
  if (!pass->turn_off_after) return;
  if (!pass->memory.taking.empty()) {
    pass->off_kept = true;
    return;
  }
  sync::TurnOffThemeMemory(&pass->memory);
}

// A pass abandoned after the vault acknowledged some of its commands, or after the switch went off: the notes again (off if it went off), with the marker that goes with
// them (RecordProgress), as its final save would have.
std::unique_ptr<ThemeSyncPass> RecordAbandonedOnFiles(std::unique_ptr<ThemeSyncPass> pass) {
  // A pass whose notes could not be read has nothing to record: its copy of them is the host's older one (the host forgets what it loaded when it gives a pass up), and
  // turning it off and saving it would write that copy over the newer notes on disk. The switch is applied by a later pass that reads them (offs_applied_ stays behind). The same
  // for a pass that could not tell its themes folder.
  if (NotesStay(*pass)) return pass;
  TurnOffAfter(pass.get());
  RecordProgress(pass.get());
  return pass;
}

// Whether the themes folder found is not the one the notes were made with: it has another folder's marker, or an older generation of the same folder's (a copy made before the
// pass that recorded the notes). A folder with no marker is not told by this (the plan forgets its base; each caller says what it does with that). One predicate for the plan and
// for a switch-off: a take recorded for the notes' folder is neither finished nor erased in a folder like this one; it is for the folder it was made in to finish.
bool TakeIsElsewhere(const sync::ThemeMemory& memory, const std::optional<sync::ThemeMarker>& found) {
  return found && !memory.marker.empty() && (found->folder != memory.marker.folder || found->generation < memory.marker.generation);
}

// Finishes the takes that were cut short, before their folders are read. Returns the themes that stay unfinished, or none (not an empty set) when the marker of the themes
// folder could not be read, or could not be renewed before a take was put back or a base moved: which folder this is cannot be told, no take is finished or dropped on a guess,
// and an empty set would look the same as "nothing is left".
// `switching_off`: no plan binds the notes to this folder first, so a take is finished only in the folder it was made in: the same config folder, whose marker is there and is the
// one the notes were made with, at its generation or a later one (an older copy of the same folder is not the one: its marker has a lower generation). In any other (another
// config folder, a folder with no marker, another's marker or an older generation) the take is left as it is (not finished, not dropped, not counted as unfinished) and the base
// is not touched: it is finished in the folder it was made in, where the next pass finds it.
// A take that belongs to another themes folder than the one here (another folder's marker, or an older generation of its own: TakeIsElsewhere, the same on the plan and on a
// switch-off) is neither finished nor dropped by this function: it is listed in `pass->takes_elsewhere`, and PlanOnFiles drops it once the pass
// has a usable snapshot, so a pass that ends before that (the themes folder cannot be listed) saves nothing erased.
std::optional<std::set<std::string>> FinishTakes(ThemeSyncPass* pass, const sync::Crypto& crypto, bool switching_off = false) {
  sync::ThemeMemory& memory = pass->memory;
  const ThemeMarkerRead marker = ReadThemeMarker(pass->config_folder);
  if (marker.kind == ThemeMarkerRead::Kind::kError) return std::nullopt;
  std::optional<sync::ThemeMarker> found = marker.Found();
  // The marker is renewed (and the notes saved with it) before the first change to a file here, or before the base moves; `found` is then the new one.
  auto renew = [&]() {
    if (!MarkerFirst(pass, found)) return false;
    if (pass->marker_first) found = pass->marker;
    return true;
  };
  std::set<std::string> unfinished;
  for (auto it = memory.taking.begin(); it != memory.taking.end();) {
    const auto& [id, taking] = *it;
    // In another themes folder than it was made in (another folder's marker, or an older generation of this one's), there is nothing of it to finish.
    const bool elsewhere = TakeIsElsewhere(memory, found);
    if (switching_off &&
        (!found || memory.marker.empty() || elsewhere || (!memory.config_folder.empty() && memory.config_folder != pass->config_folder.AsUTF8Unsafe()))) {
      ++it;
      continue;
    }
    if (elsewhere) {
      pass->takes_elsewhere.push_back(id);
      ++it;
      continue;
    }
    const std::string what = "finish " + taking.backup;
    bool finished = false;
    std::string version_now;
    if (!Cancelled(*pass) && pass->retries.May(id, what, pass->now_ms)) {
      // A take is put back, which changes files here: the marker is renewed first. A folder that has changed (no marker, a lower generation) has its base forgotten by the plan, and
      // there is nothing to protect in it. A download's record has no copy to put back; it changes nothing here, and the base is what is protected (below).
      if (!taking.backup.empty() && !sync::ThemesFolderChanged(memory, found) && !renew()) return std::nullopt;
      finished = FinishInterruptedTake(pass->config_folder, crypto, id, taking, base::Time::Now(), &version_now);
      if (finished) {
        pass->retries.Done(id);
        if (!taking.backup.empty()) pass->wrote = true;
      } else {
        pass->retries.Failed(id, what, pass->now_ms);
      }
    }
    if (finished) {
      // A take that went through whole but was never recorded as done (the marker could not be renewed, or the notes not saved, before the program stopped): the folder holds
      // the version it was making, and the notes still say the one it replaced. Recorded as a successful take records it, the version taken is the base; left as it was, the
      // folder would read as an edit of the old base, and be sent over whatever another computer has published since. The same for a download that was recorded (its record has
      // no copy) and went through. A take that was put back leaves the base where it was, and so does a version that is neither (the person changed the folder: that is an edit,
      // as any other). Only in the folder the notes were made with (its marker is there and is theirs: another folder, or one with no marker, says nothing of this base), and
      // the entry keeps its `no_delete` (only the version moves). The marker is renewed before the base moves (renew), if this pass has not renewed it yet.
      if (!version_now.empty() && version_now == taking.to && !sync::ThemesFolderChanged(memory, found)) {
        if (const auto entry = memory.base.find(id); entry != memory.base.end() && entry->second.hash == taking.from) {
          if (!renew()) return std::nullopt;
          entry->second = sync::ThemeBaseEntry{taking.to, entry->second.no_delete};
        }
      }
      it = memory.taking.erase(it);
    } else {
      unfinished.insert(id);
      ++it;
    }
  }
  return unfinished;
}

// What a change to a file in the themes folder is asked for first (the callbacks of DownloadTheme, TakeTheme and RemoveTheme, which call it when everything that can be checked
// has been and the next thing they do is the change): the marker is renewed and the notes saved with it (MarkerFirst), then the record of the change, if it has one (`recorded`:
// a take's or a download's, saved before any file is replaced, so that a pass cut short is finished at the next look). False from here stops the change before it is made.
bool BeforeTheChange(ThemeSyncPass* pass, const std::string& id, const std::optional<sync::ThemeTaking>& recorded) {
  if (recorded) pass->memory.taking[id] = *recorded;
  if (!MarkerFirst(pass, pass->marker)) return false;
  if (!recorded) return true;
  if (SaveMemory(pass)) return true;
  pass->problem = kMemoryProblem;
  return false;
}

// For the history of the config folder (crescent/config_history.h), in which the change is then listed as sync's: the files of the theme as the step is about to make them. Another
// file that a theme folder has stays where it is in a download and in a take, and goes with the folder in a removal. Gives what DropThemeNotes takes back when nothing was changed.
std::vector<std::string> NoteThemeStep([[maybe_unused]] const sync::ThemeStep& step) {
#if BUILDFLAG(IS_POSIX)
  const std::string folder = std::string(config::kThemesFolderName) + "/" + step.id;
  if (step.action == sync::ThemeStep::Action::kRemove) return NoteConfigReplace(folder, {}, config::HistorySource::kSync);
  std::vector<std::string> noted;
  const auto note = [&](const char* name, const std::optional<std::string>& bytes) {
    for (std::string& path : NoteConfigWrite(folder + "/" + name, bytes, config::HistorySource::kSync)) noted.push_back(std::move(path));
  };
  note(config::kThemePaletteFileName, step.content.colors);
  note(config::kThemeFileName, step.content.toml);
  note(config::kLightModeFileName, step.content.light ? std::optional<std::string>(std::string()) : std::nullopt);
  return noted;
#else
  return {};
#endif
}
void DropThemeNotes([[maybe_unused]] const std::vector<std::string>& noted) {
#if BUILDFLAG(IS_POSIX)
  DropConfigNotes(noted);
#endif
}

// A step that changes files here.
ThemeWrite WriteStep(ThemeSyncPass* pass, const sync::Crypto& crypto, const sync::ThemeStep& step) {
  ThemeWrite outcome = ThemeWrite::kFailed;
  if (Cancelled(*pass)) return outcome;
  std::vector<std::string> noted;
  switch (step.action) {
    case sync::ThemeStep::Action::kDownload: {
      // A theme that was in step before (it has a base and is missing here) is recorded as a take is: from the base's version to the one that is downloaded, with no copy (nothing is
      // replaced). Done and not recorded as done, the folder holds the new version while the notes still say the old base, and another computer's newer version would find
      // it an edit. A first download (no base) has no record: there is nothing to move.
      std::optional<sync::ThemeTaking> recorded;
      if (const auto entry = pass->memory.base.find(step.id); entry != pass->memory.base.end()) recorded = sync::ThemeTaking{entry->second.hash, step.hash, std::string()};
      noted = NoteThemeStep(step);
      outcome = DownloadTheme(pass->config_folder, step.id, step.content, [pass, &step, &recorded]() { return BeforeTheChange(pass, step.id, recorded); });
      if (recorded) pass->memory.taking.erase(step.id);
      if (outcome == ThemeWrite::kDone) pass->quiet.Wrote(step.id, step.content, pass->now_ms);
      break;
    }
    case sync::ThemeStep::Action::kTake:
      // The take is saved before any file is replaced, so a crash in the middle of it is finished at the next look.
      noted = NoteThemeStep(step);
      outcome = TakeTheme(pass->config_folder, crypto, step.id, step.expected, step.content, base::Time::Now(), [pass, &step](const std::string& backup) {
        return BeforeTheChange(pass, step.id, sync::ThemeTaking{step.expected, step.hash, backup});
      });
      if (outcome != ThemeWrite::kUnfinished) pass->memory.taking.erase(step.id);
      if (outcome == ThemeWrite::kDone) pass->quiet.Wrote(step.id, step.content, pass->now_ms);
      break;
    case sync::ThemeStep::Action::kRemove:
      noted = NoteThemeStep(step);
      outcome = RemoveTheme(pass->config_folder, crypto, step.id, step.expected, base::Time::Now(), pass->cancel ? &pass->cancel->data : nullptr,
                            [pass, &step]() { return BeforeTheChange(pass, step.id, std::nullopt); });
      if (outcome == ThemeWrite::kDone) pass->quiet.Removed(step.id);
      break;
    case sync::ThemeStep::Action::kNone:
    case sync::ThemeStep::Action::kSend:
    case sync::ThemeStep::Action::kTombstone:
      break;
  }
  if (outcome != ThemeWrite::kDone) DropThemeNotes(noted);
  return outcome;
}

// FinishTakes gave none: its marker could not be read, or could not be renewed (the pass has the folder problem), or the notes could not be saved with the renewed one (the
// pass already says so, and that is the problem to show: the marker was written, the folder is known).
void FinishTakesFailed(ThemeSyncPass* pass) {
  if (pass->problem == kMemoryProblem) return;
  pass->folder_unknown = true;
  pass->problem = kFolderProblem;
}

// Plans, saves what must be saved before anything is changed, and does the steps that only change files here.
std::unique_ptr<ThemeSyncPass> PlanOnFiles(std::unique_ptr<ThemeSyncPass> pass) {
  LoadMemory(pass.get());
  if (pass->memory_error) {
    // Notes that could not be read are not the notes: what the pass holds is the copy the host took before (after a Move, the base that was forgotten on the disk), and a plan
    // made from it could overwrite an edit. Nothing is planned, sent or taken; the next pass reads the notes again (OnSaved does not take them as loaded).
    pass->problem = kMemoryUnreadableProblem;
    return pass;
  }
  // The marker that says which themes folder the notes were made with: one that cannot be read (an error, not "absent") says nothing. Before anything is finished, swept,
  // bound or planned the pass ends with a problem, so nothing is sent, written or forgotten: a marker taken for missing would forget every remembered theme.
  if (ReadThemeMarker(pass->config_folder).kind == ThemeMarkerRead::Kind::kError) {
    pass->folder_unknown = true;
    pass->problem = kFolderProblem;
    return pass;
  }
  sync::ThemeMemory& memory = pass->memory;
  if (pass->turn_off_first) sync::TurnOffThemeMemory(&memory);
  sync::BindThemeMemory(&memory, pass->vault, pass->device, pass->config_folder.AsUTF8Unsafe());
  if (pass->refuse) {
    sync::RefuseThemeDeletions(&memory);
  } else if (pass->hold) {
    HoldRemembered(&memory, pass->confirm);
  }
  if (!pass->confirm.empty()) sync::ConfirmThemeDeletions(&memory, std::vector<std::string>(pass->confirm.begin(), pass->confirm.end()));

  sync::providers::OpenSslCrypto provider;
  const sync::Crypto crypto(provider.table());
  if (Cancelled(*pass)) return pass;
  const std::optional<std::set<std::string>> finishing = FinishTakes(pass.get(), crypto);
  if (!finishing) {
    // The marker could be read a moment ago and cannot now: as above, the pass ends here. Nothing was finished, swept, sent or forgotten. (If the marker was renewed and the
    // notes could not be saved with it, the problem is the notes'.)
    FinishTakesFailed(pass.get());
    return pass;
  }
  const std::set<std::string>& unfinished = *finishing;
  if (Cancelled(*pass)) return RecordWrites(std::move(pass));
  SweepThemeLeftovers(pass->config_folder, unfinished, pass->began);
  sync::ThemeSyncInput input;
  if (!sync::ReadThemeRecords(provider.table(), pass->records, &input)) {
    if (!SaveMemory(pass.get())) pass->problem = kMemoryProblem;
    return pass;
  }
  std::set<std::string> remembered, known;
  for (const auto& [id, entry] : memory.base) remembered.insert(id);
  known = remembered;
  for (const auto& [id, record] : input.records) known.insert(id);
  const ShippedThemes shipped = ReadShippedThemes(pass->defaults_folder);
  ThemeSnapshot snapshot = ReadThemeSnapshot(pass->config_folder, shipped.files, known);
  if (snapshot.marker_unknown) {
    // The marker could be read twice already and cannot now: the pass ends as for the first read, and saves nothing (what is in memory, a base cleared for another vault
    // included, was made on a folder that cannot be told).
    pass->folder_unknown = true;
    pass->problem = kFolderProblem;
    return pass;
  }
  if (snapshot.themes == sync::ThemesDir::kUnusable) {
    // The themes folder cannot be listed (or is a link): which folder this is cannot be told, and what this pass holds in memory (a take FinishTakes found to belong to another
    // folder, a base cleared for another vault) was made on a guess. It ends as for a marker that cannot be read, and saves nothing.
    pass->folder_unknown = true;
    pass->problem = kFolderProblem;
    return pass;
  }
  // A usable snapshot: the takes that belong to another folder are no more (the plan reads this one as a folder that was replaced).
  for (const std::string& id : pass->takes_elsewhere) memory.taking.erase(id);
  pass->takes_elsewhere.clear();
  for (const std::string& id : unfinished) {
    if (const auto folder = snapshot.folders.find(id); folder != snapshot.folders.end()) folder->second.held = true;
  }
  std::set<std::string> recent;
  if (snapshot.themes == sync::ThemesDir::kReady) recent = pass->quiet.Apply(&snapshot.folders, remembered, pass->now_ms);
  input.themes = snapshot.themes;
  input.folders = std::move(snapshot.folders);
  sync::ThemePass plan = sync::PlanThemePass(provider.table(), std::move(input), snapshot.marker, FreshId(), &memory);
  pass->marker = snapshot.marker;
  pass->marker_read = true;
  if (Cancelled(*pass)) return RecordWrites(std::move(pass));
  // A folder that has changed has its base forgotten and its marker renewed here, before any step: that is this pass's renewal (MarkerFirst), once the notes are saved with it.
  const bool renewed_by_plan = plan.folder_changed && !memory.marker.empty() && WriteThemeMarker(pass->config_folder, memory.marker);
  if (renewed_by_plan) pass->marker = memory.marker;
  if (!SaveMemory(pass.get())) {
    pass->problem = kMemoryProblem;
    return pass;
  }
  if (renewed_by_plan) pass->marker_first = true;
  pass->planned = true;
  pass->base_before = memory.base;

  std::set<std::string> writing = unfinished;  // the themes a failed write is still remembered for
  for (sync::ThemeStep& step : plan.steps) {
    if (step.action == sync::ThemeStep::Action::kSend || step.action == sync::ThemeStep::Action::kTombstone) {
      pass->commands.push_back(std::move(step));
      continue;
    }
    if (Cancelled(*pass)) break;
    bool done = true;
    bool cannot_write = false;
    if (step.action != sync::ThemeStep::Action::kNone) {
      writing.insert(step.id);
      const std::string what = base::NumberToString(static_cast<int>(step.action)) + " " + step.expected + " " + step.hash;
      ThemeWrite outcome = ThemeWrite::kFailed;
      if (pass->retries.May(step.id, what, pass->now_ms)) {
        outcome = WriteStep(pass.get(), crypto, step);
        if (outcome == ThemeWrite::kFailed || outcome == ThemeWrite::kUnfinished) {
          pass->retries.Failed(step.id, what, pass->now_ms);
        } else {
          pass->retries.Done(step.id);
        }
      }
      if (pass->folder_unknown) {
        // The marker could not be renewed before the change (MarkerFirst): nothing was changed by this step, and nothing more is tried. The pass ends with the folder problem and
        // saves nothing more; the standings it made are not shown (the plan did not complete).
        pass->planned = false;
        break;
      }
      done = outcome == ThemeWrite::kDone;
      cannot_write = outcome == ThemeWrite::kFailed || outcome == ThemeWrite::kUnfinished;
    }
    if (done) {
      sync::FinishThemePassStep(step, &memory);
      if (step.action != sync::ThemeStep::Action::kNone) pass->wrote = true;
    }
    if (cannot_write) {
      pass->standings[step.id] = sync::ThemeStanding{step.id, false, "CANNOT_WRITE"};
    } else {
      sync::NoteThemeStanding(step, recent.count(step.id) > 0, done, pass->before, &pass->standings);
    }
  }
  for (const std::string& id : unfinished) pass->standings[id] = sync::ThemeStanding{id, false, "CANNOT_WRITE"};
  pass->retries.Keep(writing);
  const std::optional<int64_t> quiet = pass->quiet.NextDue(pass->now_ms);
  const std::optional<int64_t> retry = pass->retries.NextDue(pass->now_ms);
  pass->due_ms = quiet && retry ? std::min(*quiet, *retry) : quiet ? quiet : retry;
  return RecordWrites(std::move(pass));
}

std::unique_ptr<ThemeSyncPass> SaveOnFiles(std::unique_ptr<ThemeSyncPass> pass) {
  if (NotesStay(*pass)) return pass;  // a pass whose notes could not be read planned nothing and writes nothing over them; one that could not tell its folder saves nothing either
  TurnOffAfter(pass.get());
  // The marker is renewed only after a pass that changed which themes are remembered, their versions or what may delete, so a quiet pass wakes no watcher. It is
  // written before the memory: a crash between the two leaves a marker ahead of the memory, which is harmless. A themes folder put in place of the one the plan
  // read is not stamped with this one's marker: the next pass sees that it is another. A pass that was cancelled (given up, or its party changed) writes no marker here,
  // but still saves what it did: the commands the vault acknowledged.
  if (Cancelled(*pass)) {
    // Except in a folder with no marker yet (a first sync): there the notes are saved with the marker that goes with them, or the next pass would find the folder replaced
    // and forget what they remember.
    if (pass->planned && !pass->marker && !pass->memory.base.empty()) {  // the folder had no marker when the plan read it
      RecordProgress(pass.get());
    } else if (!SaveMemory(pass.get(), /*even_if_cancelled=*/true)) {
      pass->problem = kMemoryProblem;
    }
    return pass;
  }
  if (!RenewMarker(pass.get())) return pass;  // the marker the notes need could not be checked or written: nothing is saved, and the pass says so
  // Saved also if the flag was set meanwhile (while the marker was written): the notes are the record of what was done, and they carry the marker just written.
  if (!SaveMemory(pass.get(), /*even_if_cancelled=*/true)) pass->problem = kMemoryProblem;
  return pass;
}

// Only reads the memory, for the link gate.
std::unique_ptr<ThemeSyncPass> ReadMemoryOnFiles(std::unique_ptr<ThemeSyncPass> pass) {
  if (pass->loaded) {
    // Read by an earlier pass (a memory that could not be read is never kept as loaded): what it says of the vault is what the adoption needs.
    pass->memory_read.kind = sync::MemoryRead::Kind::kPresent;
    pass->memory_read.vault = pass->memory.vault;
    return pass;
  }
  LoadMemory(pass.get());
  return pass;
}

// The Move's first write (docs/plans/v0.2/sync-phase-1.md 3.1 and 5.1), made before the owner is written: the notes on disk forget the common ground, that is, every theme's base and
// every confirmed deletion (the `mass_held` marks are in the base and go with it). With no common ground nothing can be deleted under any owner: a theme on both sides with other
// content is DIFFERENT_THEME, a theme on one side only is added to the other. So whichever owner the next start finds on the disk (the old one, or the new one whose confirmation
// never came), no edit is overwritten and nothing is deleted, with no flag in memory to lose. The notes are read from the DISK, not taken from memory, and are not written over when
// they cannot be read. Everything else in them (the marker, a take that was cut short, the vault they were made with) stays. True when the notes on disk now hold no common
// ground: nothing remembered, or the save succeeded.
bool ForgetCommonGroundOnFiles(base::FilePath memory_file) {
  ThemeSyncPass notes;
  notes.memory_file = std::move(memory_file);
  LoadMemory(&notes);
  if (notes.memory_error) return false;
  notes.memory.base.clear();
  notes.memory.confirmed.clear();
  return SaveMemory(&notes);
}

std::unique_ptr<ThemeSyncPass> TurnOffOnFiles(std::unique_ptr<ThemeSyncPass> pass) {
  LoadMemory(pass.get());
  if (pass->memory_error) return pass;  // a memory that could not be read is not written over, and is not said to be off
  // The notes are turned off after the takes are finished, not before: finishing a take may save them (the marker is renewed first, MarkerFirst), and notes saved as off with a
  // half-replaced theme still recorded would be left that way.
  // A take that was cut short is put back when sync is switched off (FinishInterruptedTake): it only restores the folder's own earlier copy from its local backup and
  // removes the half-written files, so nothing of any vault is written. A pause does not do it (may_write is false there); the next owner pass does.
  if (pass->may_write && !pass->memory.taking.empty()) {
    sync::providers::OpenSslCrypto provider;
    const std::optional<std::set<std::string>> unfinished = FinishTakes(pass.get(), sync::Crypto(provider.table()), /*switching_off=*/true);
    if (!unfinished) {
      // The marker cannot be read: which folder this is cannot be told, so no take is finished or dropped on a guess, and the notes are not saved as off with a half-replaced
      // theme still recorded. The pass says so; it is tried again at the next look (the notes still say on). (If the marker was renewed and the notes could not be saved with
      // it, the problem is the notes'.)
      FinishTakesFailed(pass.get());
      return pass;
    }
    if (!unfinished->empty()) {
      // A take that could not be finished (its copy cannot be read, a file cannot be put back) is still recorded: the notes are not saved as off with a half-replaced theme left
      // behind and nothing said. The pass says so and keeps nothing of what it holds (NotesStay), so the next look reads the notes again and tries again.
      pass->folder_unknown = true;
      pass->problem = kTakeProblem;
      return pass;
    }
  }
  sync::TurnOffThemeMemory(&pass->memory);
  pass->off_saved = SaveMemory(pass.get()) && !pass->memory.on;
  return pass;
}

// The vault that answered refused what was asked as planned for another vault.
bool RefusedAsAnotherVault(const std::string& answer) {
  const std::optional<base::DictValue> refused = base::JSONReader::ReadDict(answer, base::JSON_PARSE_RFC);
  const std::string* error = refused ? refused->FindString("error") : nullptr;
  return error && *error == "WRONG_VAULT";
}

std::optional<base::DictValue> Answer(const std::string& text) {
  std::optional<base::DictValue> answer = base::JSONReader::ReadDict(text, base::JSON_PARSE_RFC);
  if (!answer || !answer->FindBool("ok").value_or(false)) return std::nullopt;
  return answer;
}

}  // namespace

ThemeSyncHost::ThemeSyncHost(Options options) : options_(std::move(options)) {}
ThemeSyncHost::~ThemeSyncHost() = default;

void ThemeSyncHost::Start() {
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&ThemeSyncHost::Look, weak_.GetWeakPtr()));
}

base::CallbackListSubscription ThemeSyncHost::Subscribe(base::RepeatingClosure callback) { return subscribers_.Add(std::move(callback)); }

void ThemeSyncHost::Show(View view) {
  // Said for the rest of the run wherever the card is drawn from, once theme sync is on and a Hub or pairing is there to be paused on.
  view.move_unconfirmed = move_unconfirmed_ && (view.on || view.link_on) && view.available;
  if (view == view_) return;
  view_ = std::move(view);
  subscribers_.Notify();
}

// The browser's word, and one more reason to hold: a Move was confirmed and the pairing has not completed a pull that was ASKED after it (finding 4 of the second review, and
// finding 1 of the third). The replica's copy of the vault is as old as the question that fetched it. A pull asked before the Move, whose answer is applied after it, holds a theme
// the new party deleted meanwhile; judging it by when the callback ran would call it fresh, the hold would end, the cached theme would make a common ground after the quiet time
// and the next pass would remove it here with a backup. Nothing is planned from such a pull: not read, not sent, not taken in. The Hub's own computer reads its vault itself and
// waits for nothing. Kept in memory only; a restart is a fresh start (the Move's own limit, section 10).
ThemeSyncHost::Place ThemeSyncHost::PlaceNow() {
  Place place = options_.place.Run();
  waiting_for_pull_ = false;
  if (!moved_at_.is_null() && place.available) {
    if (!place.joined || place.pull_started > moved_at_) {
      moved_at_ = base::Time();
    } else {
      place.held = true;
      waiting_for_pull_ = true;
    }
  }
  return place;
}

bool ThemeSyncHost::MoveBlocks() const { return moving_ || awaiting_move_vault_ || move_unconfirmed_; }

bool ThemeSyncHost::HoldsForFreshPull(const Place& place) const {
  if (moved_at_.is_null() || !place.available || !place.joined) return false;
  return !(place.pull_started > moved_at_);
}

bool ThemeSyncHost::Stopped() {
  const Place place = PlaceNow();
  const bool stopped = !(place.on || (link_only_ && place.link_on)) || !place.available || place.held;
  // Seen here as in a look: the run is broken, also if all is back before the next look.
  if (stopped) Disarm();
  return stopped;
}

std::unique_ptr<ThemeSyncPass> ThemeSyncHost::NewPass() {
  auto pass = std::make_unique<ThemeSyncPass>();
  pass->run = run_;
  pass->config_folder = options_.config_folder;
  pass->defaults_folder = options_.defaults_folder;
  pass->memory_file = options_.memory_file;
  pass->vault = vault_;
  pass->device = device_;
  pass->now_ms = (base::TimeTicks::Now() - base::TimeTicks()).InMilliseconds();
  pass->before = view_.standings;
  pass->memory = memory_;
  pass->saved = saved_;
  pass->loaded = loaded_;
  pass->quiet = quiet_;
  pass->retries = retries_;
  pass->began = base::Time::Now();
  pass->offs = offs_;
  pass->hold = !armed_;
  pass->epoch = disarms_;
  pass->cancel = cancel_;
  pass->turn_off_first = offs_ != offs_applied_;
  return pass;
}

void ThemeSyncHost::Look() {
  if (awaiting_move_vault_ && base::TimeTicks::Now() - move_asked_at_ >= kPassTimeout) GiveUpMoveWait();
  const Place place = PlaceNow();
  // Every condition that breaks the run is taken here, before any early return: a pass that is under way (`busy_`) does not hide it.
  if (!place.on) {
    ++offs_;
    // A switch that was off breaks the run, also if it is on again before a pass has seen it. A pass that only looks after the link was begun with it off, and goes on.
    if (!busy_ || !link_only_) Disarm();
  }
  if (!place.available) Disarm();  // signed out, or no Hub, also if it is back before the answer that is awaited
  if (place.held) Disarm();       // the Hub is being moved
  SeeParty(CurrentParty());          // another party is evidence even when nothing else of this look comes of it
  if (moving_) return;                // the Move's own completion looks (OnMoveStored): nothing starts on an owner the storage has not confirmed
  if (busy_) {
    if (base::TimeTicks::Now() - started_ < kPassTimeout) {
      again_ = true;
      return;
    }
    // Given up on: its file task writes nothing more once it has seen the flag, and deletions are disarmed. What the task already saved is newer than what is held here, so
    // it is read again.
    if (cancel_) cancel_->data.store(true);
    Disarm();
    ++run_;
    busy_ = false;
    loaded_ = false;
  }
  if (!place.on) {
    const bool writes = TurnOff(place);
    if (!place.link_on) return;
    if (writes) return;  // OnTurnedOff looks again
  }
  if (!timer_.IsRunning()) timer_.Start(FROM_HERE, kLookEvery, base::BindRepeating(&ThemeSyncHost::Look, base::Unretained(this)));
  View view = view_;
  view.on = place.on;
  view.link_on = place.link_on;
  view.available = place.available;
  if (!place.available) {
    view.link = sync::ConfigLinkState::kNoParty;
    view.standings.clear();
    view.ask_delete.clear();
    view.problem.clear();
    Show(std::move(view));
    return;
  }
  Show(std::move(view));
  if (place.held) {
    // Waiting for the first pull after a Move: asked again soon, the pull does not tell the host.
    if (waiting_for_pull_) soon_.Start(FROM_HERE, kLookWhilePullWaits, base::BindOnce(&ThemeSyncHost::Look, base::Unretained(this)));
    return;
  }
  busy_ = true;
  started_ = base::TimeTicks::Now();
  cancel_ = base::MakeRefCounted<base::RefCountedData<std::atomic<bool>>>(std::in_place, false);
  bound_ = false;
  link_only_ = !place.on;
  asked_party_ = CurrentParty();
  options_.call.Run("status", "{}", base::BindOnce(&ThemeSyncHost::OnStatus, weak_.GetWeakPtr(), run_));
}

bool ThemeSyncHost::TurnOff(const Place& place) {
  timer_.Stop();
  soon_.Stop();
  due_.Stop();
  retries_ = sync::ThemeRetries();
  confirm_.clear();
  refuse_ = false;
  View view;
  view.available = place.available;
  if (place.link_on) {
    // The link is judged for the other switch: what was said of it stays until the next judgement.
    view.link_on = true;
    view.link = view_.link;
    view.link_newer = view_.link_newer;
    view.owner_account = view_.owner_account;
    view.party_account = view_.party_account;
    view.party_vault = view_.party_vault;
    if (!view_.on) view.problem = view_.problem;
  }
  Show(std::move(view));
  quiet_ = sync::ThemeQuietTime();
  // (Notes that were not saved as off, though they are off here, are written again.)
  if (loaded_ && !memory_.on && !saved_.on && memory_.confirmed.empty() && (memory_.taking.empty() || !place.available)) return false;
  busy_ = true;
  started_ = base::TimeTicks::Now();
  std::unique_ptr<ThemeSyncPass> pass = NewPass();
  pass->cancel.reset();
  pass->may_write = place.available;
  options_.file_runner->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&TurnOffOnFiles, std::move(pass)),
                                                   base::BindOnce(&ThemeSyncHost::OnTurnedOff, weak_.GetWeakPtr()));
  return true;
}

void ThemeSyncHost::OnTurnedOff(std::unique_ptr<ThemeSyncPass> pass) {
  if (pass->run != run_) return;
  memory_ = std::move(pass->memory);
  saved_ = std::move(pass->saved);
  loaded_ = !NotesStay(*pass);  // a memory that could not be read is read again, not taken for an empty one; so is one made while a take stayed unfinished
  // The switch is taken as applied only when the notes were saved as off (or already read so): a notes file that could not be read is turned off by a later pass.
  if (pass->off_saved) offs_applied_ = pass->offs;
  if (!pass->problem.empty()) {  // the folder could not be told: shown, and the switch-off is tried again
    View view = view_;
    view.problem = pass->problem;
    Show(std::move(view));
  }
  if (pass->wrote && options_.wrote_themes) options_.wrote_themes.Run();
  const Place place = PlaceNow();
  if (!place.on && place.link_on) {
    // The link's part, which waited for this. Notes that could not be turned off are tried again with the timer, not at once.
    if (pass->off_saved) again_ = true;
    if (!timer_.IsRunning()) timer_.Start(FROM_HERE, kLookEvery, base::BindRepeating(&ThemeSyncHost::Look, base::Unretained(this)));
  }
  End();
}

void ThemeSyncHost::OnStatus(int run, std::string answer) {
  if (run != run_) return;
  started_ = base::TimeTicks::Now();  // each answer is progress
  const std::optional<base::DictValue> status = Answer(answer);
  const std::string* vault = status ? status->FindString("vault") : nullptr;
  const std::string* device = status ? status->FindString("device") : nullptr;
  if (!vault || !device || vault->empty() || device->empty() || Stopped()) {
    End();
    return;
  }
  // The pass is bound to one party, taken here once: the account open now, with the vault that answered. A pairing that changed between the question and the answer
  // (the answer is of one vault, the account is of the other) is not a party: the pass ends and the next one looks again.
  const sync::ConfigParty now = CurrentParty();
  const sync::ConfigParty answered{now.account, *vault};
  SeeParty(now);
  SeeParty(answered);
  if (!sync::SameParty(answered, asked_party_) || !sync::SameParty(answered, now)) {
    EndAndLookSoon();
    return;
  }
  vault_ = *vault;
  device_ = *device;
  party_ = answered;
  bound_ = true;
  // A joined computer's replica says how much waits in its queue; the Hub's own computer has none (nothing is reported).
  const base::DictValue* core = status->FindDict("core");
  const std::optional<double> waiting = core ? core->FindDouble("pending") : std::nullopt;
  queued_ = waiting && *waiting > 0;
  Gate(/*adopted=*/false);
}

sync::ConfigParty ThemeSyncHost::CurrentParty() const {
  if (!options_.link.party) return sync::ConfigParty();
  return options_.link.party.Run();
}

bool ThemeSyncHost::PartyChanged() const { return !sync::SameParty(party_, CurrentParty()); }

void ThemeSyncHost::EndAndLookSoon() {
  Disarm();  // only a change of party, or a refusal as of another vault, gets here
  soon_.Start(FROM_HERE, kLookAfterCommand, base::BindOnce(&ThemeSyncHost::Look, base::Unretained(this)));
  End();
}

void ThemeSyncHost::PartyMayHaveChanged() {
  const sync::ConfigParty now = CurrentParty();
  SeeParty(now);
  if (busy_ && bound_ && cancel_ && !sync::SameParty(party_, now)) cancel_->data.store(true);
}

// What a Move needs of the place and the dialog before anything else: the switch is on, a Hub or pairing is there and not being moved, the link can be read and written, and the dialog
// named a vault (a stopped Hub has an empty one, which would match any).
bool ThemeSyncHost::MovePlaceOk(const Place& place, const sync::ConfigParty& named) const {
  return (place.on || place.link_on) && place.available && !place.held && options_.link.read && options_.link.write_durable && !named.vault.empty();
}

void ThemeSyncHost::MoveToParty(const sync::ConfigParty& named, base::OnceCallback<void(MoveResult)> done) {
  // Everything is asked again, now. The view is only what the last pass left (a switch turned off while a pass is busy leaves a paused view behind), and the stored link and
  // the open party may have changed since the dialog was drawn. A Hub that has stopped, or is being moved, is not a party: its empty vault would match any named one.
  const Place place = PlaceNow();
  if (moving_ || move_unconfirmed_ || !MovePlaceOk(place, named)) {
    std::move(done).Run(MoveResult::kPartyChanged);
    return;
  }
  const sync::ConfigParty now = CurrentParty();
  if (!now.vault.empty()) {
    BeginMove(named, now, /*resume=*/false, std::move(done));
    return;
  }
  // The vault open now cannot be told at once (the Hub's own computer, or a pairing whose replica has not named it): it is asked for, and it must be the one named (finding 4 of the
  // third review). The Hub of the dialog may have been retired and another made under the same account while the dialog was open; the empty vault of `PartyNow` matched both.
  // Nothing starts meanwhile, and the answer is checked as the first thing, again.
  moving_ = true;
  awaiting_move_vault_ = true;
  move_asked_at_ = base::TimeTicks::Now();
  move_vault_done_ = std::move(done);
  options_.call.Run("status", "{}", base::BindOnce(&ThemeSyncHost::OnMoveVault, weak_.GetWeakPtr(), named, now.account, ++move_asks_));
}

void ThemeSyncHost::GiveUpMoveWait() {
  // No answer for as long as a pass may wait: nothing was written, so the Move ends as one for a party that changed (the card asks again), and nothing started meanwhile.
  awaiting_move_vault_ = false;
  moving_ = false;
  std::move(move_vault_done_).Run(MoveResult::kPartyChanged);
}

void ThemeSyncHost::OnMoveVault(sync::ConfigParty named, std::string account, int ask, std::string answer) {
  // An answer to a question that was given up (or to an earlier Move's) is nobody's.
  if (!awaiting_move_vault_ || ask != move_asks_) return;
  awaiting_move_vault_ = false;
  base::OnceCallback<void(MoveResult)> done = std::move(move_vault_done_);
  moving_ = false;
  const std::optional<base::DictValue> status = Answer(answer);
  const std::string* vault = status ? status->FindString("vault") : nullptr;
  const sync::ConfigParty open = CurrentParty();
  const Place place = PlaceNow();
  if (!vault || vault->empty() || open.account != account || !MovePlaceOk(place, named)) {
    std::move(done).Run(MoveResult::kPartyChanged);
    Look();  // nothing started while the vault was asked for
    return;
  }
  BeginMove(named, sync::ConfigParty{open.account, *vault}, /*resume=*/true, std::move(done));
}

void ThemeSyncHost::BeginMove(const sync::ConfigParty& named, const sync::ConfigParty& now, bool resume, base::OnceCallback<void(MoveResult)> done) {
  // The link as it reads now, with what kind of unreadable it is: one a later Crescent wrote is never written over (CheckMove). `now` has the vault that is open now.
  const sync::MoveCheck check = sync::CheckMove(named, options_.link.read.Run(), sync::ConfigParty{view_.party_account, view_.party_vault}, now);
  if (check.kind != sync::MoveCheck::Kind::kWrite) {
    std::move(done).Run(MoveResult::kPartyChanged);
    if (resume) Look();
    return;
  }
  // Nothing starts until the storage holds the owner (Look and Gate see `moving_`), and the run is broken: the Move is not a pass of the owner.
  moving_ = true;
  Disarm();
  // The pass under way is given up, as one that has had no answer for too long is (Look): its answers are not heard any more, so nothing of it posts a save of its own notes after
  // the one below, and the notes are read again from the disk by the next pass.
  if (busy_) {
    if (cancel_) cancel_->data.store(true);
    ++run_;
    busy_ = false;
  }
  loaded_ = false;
  // First the notes forget the common ground, and only when that is saved the owner is written (OnMoveForgotten).
  options_.file_runner->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&ForgetCommonGroundOnFiles, options_.memory_file),
                                                   base::BindOnce(&ThemeSyncHost::OnMoveForgotten, weak_.GetWeakPtr(), named, now, std::move(done)));
}

void ThemeSyncHost::OnMoveForgotten(sync::ConfigParty named, sync::ConfigParty now, base::OnceCallback<void(MoveResult)> done, bool saved) {
  if (!saved) {
    // The notes could not be saved (or could not be read, which is never written over): nothing else is written, and no Move is made. The owner was not attempted, but the card does
    // not offer a second try in this run: a disk that cannot take the notes is unlikely to take the owner, and the pause that follows is the same one as for a Move the disk did not
    // confirm (kNotStored: its sentence is shown, and nothing runs until Crescent is opened again). Nothing has changed in the folder, the vaults or the owner.
    moving_ = false;
    move_unconfirmed_ = true;
    Disarm();
    Show(view_);
    Look();
    std::move(done).Run(MoveResult::kNotStored);
    return;
  }
  // The notes on the disk hold no common ground now, and neither do the ones in memory: a notes read that fails later must not bring the old base back (a pass takes a copy of these).
  memory_.base.clear();
  memory_.confirmed.clear();
  saved_.base.clear();
  saved_.confirmed.clear();
  // The notes took a task of the file sequence: the place, the link and the party are asked again before the owner is written. A Move that stops here has changed no theme and no
  // owner, and what it saved is safe under any owner.
  const Place place = PlaceNow();
  const sync::MoveCheck check = sync::CheckMove(named, options_.link.read.Run(), sync::ConfigParty{view_.party_account, view_.party_vault}, now);
  if (!MovePlaceOk(place, named) || !sync::SameParty(now, CurrentParty()) || check.kind != sync::MoveCheck::Kind::kWrite) {
    moving_ = false;
    std::move(done).Run(MoveResult::kPartyChanged);
    Look();
    return;
  }
  options_.link.write_durable.Run(check.owner, base::BindOnce(&ThemeSyncHost::OnMoveStored, weak_.GetWeakPtr(), std::move(done)));
}

void ThemeSyncHost::OnMoveStored(base::OnceCallback<void(MoveResult)> done, bool stored) {
  moving_ = false;
  if (stored) {
    // The owner is on the disk, and the notes already hold no common ground (OnMoveForgotten): a pass is asked for once a pull that was asked after this moment has finished (PlaceNow).
    // Until then the card does not offer the question again.
    moved_at_ = base::Time::Now();
    View view = view_;
    view.link = sync::ConfigLinkState::kNoParty;
    view.link_newer = false;
    Show(std::move(view));
  } else {
    // Not confirmed: whatever the in-memory value reads as (the new owner, the old one, nothing, a value that cannot be read) is of no matter, because nothing runs on it. Every
    // pass stops at the gate as paused until Crescent is started again, and that start judges the owner the disk has: the old one if the write was lost (paused as before), the
    // new one if it was not (the Move took effect: the notes were made to forget the common ground before it, so nothing is overwritten or deleted either way).
    move_unconfirmed_ = true;
    Disarm();
    Show(view_);
  }
  Look();
  std::move(done).Run(stored ? MoveResult::kMoved : MoveResult::kNotStored);
}

void ThemeSyncHost::Disarm() {
  armed_ = false;
  ++disarms_;
  // The pass under way (once bound to its party) does nothing more: its file task writes nothing once it sees the flag, and every callback ends it. Before the binding, the
  // pass judges again anyway (OnStatus), and a flag set there would end every pass after a change of party.
  if (busy_ && bound_ && cancel_) cancel_->data.store(true);
}

bool ThemeSyncHost::PassCancelled() const { return cancel_ && cancel_->data.load(); }

void ThemeSyncHost::SeeParty(const sync::ConfigParty& party) {
  // Seeing a party other than the one the last pass was bound to is the evidence, whatever becomes of it (a pass that is cancelled, an answer that is dropped, a pairing
  // that is back before anyone looks again). The account and the vault are compared as SameParty does: a vault that cannot be told says nothing against the other.
  if (!party_.vault.empty() && !sync::SameParty(party_, party)) Disarm();
}

void ThemeSyncHost::StopWithProblem(const char* problem) {
  View view = view_;
  view.available = true;
  view.link = sync::ConfigLinkState::kNoParty;
  view.standings.clear();
  view.ask_delete.clear();
  view.problem = problem;
  Show(std::move(view));
  End();
}

void ThemeSyncHost::Gate(bool adopted) {
  using sync::ConfigLinkState;
  // A pass that began before the Move must not read the owner the Move has set in memory and not yet on disk (the pref observer's look does not start one: Look).
  if (moving_) {
    End();
    return;
  }
  if (PartyChanged() || PassCancelled()) {
    EndAndLookSoon();
    return;
  }
  if (move_unconfirmed_) {
    // The one rule that makes an unconfirmed Move harmless (4.2): nothing is judged, adopted, written or taken from the link, because nothing may run on it this run.
    sync::ConfigOwnerRead unread;
    unread.kind = sync::ConfigOwnerRead::Kind::kUnreadable;
    Pause(sync::ConfigLinkState::kUnknown, unread, party_);
    return;
  }
  sync::ConfigOwnerRead owner;
  owner.kind = sync::ConfigOwnerRead::Kind::kUnreadable;  // no way to read the link: nothing runs
  if (options_.link.read) owner = options_.link.read.Run();
  const sync::ConfigParty party = party_;
  const ConfigLinkState state = sync::JudgeConfigLink(owner, party);
  switch (state) {
    case ConfigLinkState::kNoParty:
      Disarm();
      End();
      return;
    case ConfigLinkState::kUnlinked: {
      // The first account whose vault is in use while the switch is on becomes the owner; what the memory says of the vault it was made with decides that, so it is read first.
      if (adopted) {
        StopWithProblem(kLinkProblem);  // written, and it does not read back as stored
        return;
      }
      started_ = base::TimeTicks::Now();
      options_.file_runner->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&ReadMemoryOnFiles, NewPass()),
                                                       base::BindOnce(&ThemeSyncHost::OnMemoryRead, weak_.GetWeakPtr()));
      return;
    }
    case ConfigLinkState::kUnknown:
    case ConfigLinkState::kOther:
      Pause(state, owner, party);
      return;
    case ConfigLinkState::kSame:
    case ConfigLinkState::kSameNewVault: {
      sync::ConfigOwnerRead kept = owner;
      if (const std::optional<sync::ConfigOwner> next = sync::RefreshedOwner(owner.owner, party, state)) {
        if (!options_.link.write || !options_.link.write.Run(*next)) {
          StopWithProblem(kLinkProblem);
          return;
        }
        kept.owner = *next;
      }
      Proceed(state, kept, party);
      return;
    }
  }
}

void ThemeSyncHost::OnMemoryRead(std::unique_ptr<ThemeSyncPass> pass) {
  if (pass->run != run_) return;
  started_ = base::TimeTicks::Now();
  memory_ = std::move(pass->memory);
  saved_ = std::move(pass->saved);
  loaded_ = !pass->memory_error;
  // A Move began (or failed) while the notes were read: no owner is adopted over it, now or at any later pass of this run.
  if (moving_ || move_unconfirmed_) {
    End();
    return;
  }
  if (Stopped()) {
    End();
    return;
  }
  // Adopted only for the party the pass is bound to, and only if it is still the one open and the pass was not cancelled: the memory was read meanwhile.
  if (PartyChanged() || PassCancelled()) {
    EndAndLookSoon();
    return;
  }
  const sync::Adoption adoption = sync::AdoptedOwner(/*on=*/true, party_, pass->memory_read);
  switch (adoption.kind) {
    case sync::Adoption::Kind::kNothing:
      End();
      return;
    case sync::Adoption::Kind::kUnreadableMemory:
      StopWithProblem(kMemoryUnreadableProblem);
      return;
    case sync::Adoption::Kind::kOwner:
      if (!options_.link.write || !options_.link.write.Run(adoption.owner)) {
        StopWithProblem(kLinkProblem);
        return;
      }
      Gate(/*adopted=*/true);
      return;
  }
}

void ThemeSyncHost::Proceed(sync::ConfigLinkState state, const sync::ConfigOwnerRead& owner, const sync::ConfigParty& party) {
  View view = view_;
  view.link = state;
  view.link_newer = false;
  view.owner_account = owner.kind == sync::ConfigOwnerRead::Kind::kPresent ? owner.owner.account : std::string();
  view.party_account = party.account;
  view.party_vault = party.vault;
  if (link_only_) view.problem.clear();
  Show(std::move(view));
  if (link_only_) {  // the link was all there was to do
    End();
    return;
  }
  // The pass runs under this link, bound to its party: what an earlier try left waiting in the replica's queue (a change made while the Hub was down) is sent first.
  // The call is pinned to the vault like a command, so the replica refuses it (WRONG_VAULT) if another pairing is open by now. A paused pass never gets here. With
  // nothing waiting (nearly always) the pass goes straight to the records, with the same calls as without a flush.
  if (!queued_) {
    options_.call.Run("themeRecords", sync::PinToVault("{}", vault_), base::BindOnce(&ThemeSyncHost::OnRecords, weak_.GetWeakPtr(), run_));
    return;
  }
  options_.call.Run("flush", sync::PinToVault("{}", vault_), base::BindOnce(&ThemeSyncHost::OnFlushed, weak_.GetWeakPtr(), run_));
}

void ThemeSyncHost::OnFlushed(int run, std::string answer) {
  if (run != run_) return;
  started_ = base::TimeTicks::Now();
  // As for the records: an answer after the pairing changed, or a refusal as of another vault, ends the pass. Any other answer (the Hub does not answer: what waits stays
  // queued) goes on; the plan is made from what the replica holds.
  if (PartyChanged() || PassCancelled() || RefusedAsAnotherVault(answer)) {
    EndAndLookSoon();
    return;
  }
  if (Stopped()) {
    End();
    return;
  }
  // The records of the vault that answered `status`, or none: a pairing that changed since is refused (WRONG_VAULT).
  options_.call.Run("themeRecords", sync::PinToVault("{}", vault_), base::BindOnce(&ThemeSyncHost::OnRecords, weak_.GetWeakPtr(), run_));
}

// The pause of section 4.3: nothing is read from the themes folder, asked of the vault, sent or written in the config folder. The memory is treated as when the switch goes
// off, so the first pass after sync resumes deletes nothing here or in the vault; an unanswered question about deleting is dropped, and no theme says "synced".
void ThemeSyncHost::Pause(sync::ConfigLinkState state, const sync::ConfigOwnerRead& owner, const sync::ConfigParty& party) {
  Disarm();  // first of all: whatever else this pause does may fail, and the run is broken
  soon_.Stop();
  due_.Stop();
  retries_ = sync::ThemeRetries();
  quiet_ = sync::ThemeQuietTime();
  confirm_.clear();
  refuse_ = false;
  View view;
  view.on = view_.on;
  view.link_on = view_.link_on;
  view.available = true;
  view.link = state;
  view.link_newer = owner.kind == sync::ConfigOwnerRead::Kind::kUnreadable && owner.newer;
  view.owner_account = owner.kind == sync::ConfigOwnerRead::Kind::kPresent ? owner.owner.account : std::string();
  view.party_account = party.account;
  view.party_vault = party.vault;
  Show(std::move(view));
  if (link_only_) {  // the notes of the themes were turned off before this pass began
    End();
    return;
  }
  // Every paused pass looks at the notes ON DISK, not at what is remembered of them here: a write that failed earlier (or was lost) is made again.
  started_ = base::TimeTicks::Now();
  std::unique_ptr<ThemeSyncPass> pass = NewPass();
  pass->loaded = false;
  pass->cancel.reset();  // the pause's own write is never cancelled
  options_.file_runner->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&TurnOffOnFiles, std::move(pass)),
                                                   base::BindOnce(&ThemeSyncHost::OnTurnedOff, weak_.GetWeakPtr()));
}

void ThemeSyncHost::OnRecords(int run, std::string answer) {
  if (run != run_) return;
  started_ = base::TimeTicks::Now();
  // An answer that arrives after the pairing changed is nobody's: not even looked at. The same for one the vault refused as of another vault.
  if (PartyChanged() || PassCancelled() || RefusedAsAnotherVault(answer)) {
    EndAndLookSoon();
    return;
  }
  if (!Answer(answer) || Stopped()) {
    End();
    return;
  }
  std::unique_ptr<ThemeSyncPass> pass = NewPass();
  pass->records = std::move(answer);
  pass->confirm = std::exchange(confirm_, {});
  pass->refuse = std::exchange(refuse_, false);
  options_.file_runner->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&PlanOnFiles, std::move(pass)),
                                                   base::BindOnce(&ThemeSyncHost::OnPlanned, weak_.GetWeakPtr()));
}

void ThemeSyncHost::OnPlanned(std::unique_ptr<ThemeSyncPass> pass) {
  if (pass->run != run_) return;
  started_ = base::TimeTicks::Now();
  // The pass was bound to a party that is not the one open now (or was told so while it wrote): nothing more is done or sent. What its file task wrote is recorded already
  // (RecordWrites), and a switch-off that came meanwhile is saved with the notes.
  if (PartyChanged() || Cancelled(*pass) || Broken(*pass)) {
    AbandonPass(std::move(pass));  // a switch-off that came meanwhile is still saved
    return;
  }
  if (pass->folder_unknown) {
    // The notes of what the vault took could not be saved with the marker they need (RenewMarker): nothing is sent, and what was not sent is shown as waiting.
    Save(std::move(pass));
    return;
  }
  RunCommands(std::move(pass));
}

bool ThemeSyncHost::Broken(const ThemeSyncPass& pass) const {
  // The run was broken while a pass that planned with deletions armed was on its way: what it planned may delete, and nothing says it still may.
  return !pass.hold && pass.epoch != disarms_;
}

void ThemeSyncHost::AbandonPass() { AbandonPass(nullptr); }

void ThemeSyncHost::AbandonPass(std::unique_ptr<ThemeSyncPass> pass) {
  // Each acknowledgement is in the notes already (RecordSentOnFiles); the marker that goes with them is renewed now, ahead of the next pass on the file sequence, so that a
  // first sync into a folder with no marker yet does not leave notes whose folder looks replaced.
  // A switch that went off meanwhile is saved with it, as Save does: a quit before the next pass must not leave the notes on.
  if (pass) pass->turn_off_after = offs_ != pass->offs;
  if (pass && (pass->sent || pass->turn_off_after)) {
    options_.file_runner->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&RecordAbandonedOnFiles, std::move(pass)),
                                                     base::BindOnce(&ThemeSyncHost::OnSentRecorded, weak_.GetWeakPtr()));
  }
  if (cancel_) cancel_->data.store(true);  // the pass's file task, if it still runs, writes nothing more
  loaded_ = false;                         // what the file sequence saved meanwhile is read again, not taken from here
  EndAndLookSoon();
}

void ThemeSyncHost::RunCommands(std::unique_ptr<ThemeSyncPass> pass) {
  if (pass->next >= pass->commands.size()) {
    pass->finished = true;
    Save(std::move(pass));
    return;
  }
  // A pass whose flag is set (the party changed, even if it is back by now) sends nothing more.
  if (PartyChanged() || Broken(*pass) || Cancelled(*pass)) {
    AbandonPass(std::move(pass));
    return;
  }
  if (Stopped()) {
    Save(std::move(pass));
    return;
  }
  // The command goes only to the vault it was planned for: the Hub or replica answers WRONG_VAULT to another, whatever pairing is open by now.
  const std::string command = sync::PinToVault(pass->commands[pass->next].command, pass->vault);
  if (command.empty()) {
    Save(std::move(pass));
    return;
  }
  options_.call.Run("command", command, base::BindOnce(&ThemeSyncHost::OnCommand, weak_.GetWeakPtr(), std::move(pass)));
}

void ThemeSyncHost::OnCommand(std::unique_ptr<ThemeSyncPass> pass, std::string answer) {
  if (pass->run != run_) return;
  started_ = base::TimeTicks::Now();
  // What the vault acknowledged is recorded, whatever the party is now: the command carried the vault it was planned for, so an acknowledgement is that vault's. A refusal as of
  // another vault is not an acknowledgement.
  const bool refused = RefusedAsAnotherVault(answer);
  const sync::ThemeStep& step = pass->commands[pass->next];
  const bool ok = !refused && Answer(answer).has_value();
  if (ok) {
    sync::FinishThemePassStep(step, &pass->memory);
    pass->sent = true;
    options_.file_runner->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&RecordSentOnFiles, std::make_unique<ThemeSyncPass>(*pass)),
                                                     base::BindOnce(&ThemeSyncHost::OnSentRecorded, weak_.GetWeakPtr()));
  }
  if (refused || PartyChanged() || Cancelled(*pass)) {
    // Nothing more is sent from this plan, and the next look judges again; what was acknowledged is already on its way to the notes.
    AbandonPass(std::move(pass));
    return;
  }
  if (!ok) pass->all_sent = false;
  sync::NoteThemeStanding(step, /*recent=*/false, ok, pass->before, &pass->standings);
  ++pass->next;
  RunCommands(std::move(pass));
}

void ThemeSyncHost::OnSentRecorded(std::unique_ptr<ThemeSyncPass> record) {
  if (record->problem.empty()) return;
  // The notes do not say what the vault took. A pass that goes on saves them again at its end; one that was given up does not, so the run is broken (nothing is deleted on
  // these notes) and the person is told.
  Disarm();
  if (!view_.problem.empty()) return;  // a newer problem is not replaced
  View view = view_;
  view.problem = record->problem;
  Show(std::move(view));
}

void ThemeSyncHost::Save(std::unique_ptr<ThemeSyncPass> pass) {
  // What was not sent keeps what was said of it.
  for (size_t i = pass->next; i < pass->commands.size(); ++i) {
    sync::NoteThemeStanding(pass->commands[i], /*recent=*/true, /*done=*/false, pass->before, &pass->standings);
  }
  pass->turn_off_after = offs_ != pass->offs;
  options_.file_runner->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&SaveOnFiles, std::move(pass)),
                                                   base::BindOnce(&ThemeSyncHost::OnSaved, weak_.GetWeakPtr()));
}

void ThemeSyncHost::OnSaved(std::unique_ptr<ThemeSyncPass> pass) {
  if (pass->run != run_) return;
  memory_ = std::move(pass->memory);
  saved_ = std::move(pass->saved);
  // A pass that could not read the notes or could not tell its folder holds a memory made on that guess (a base cleared for another vault, marks that forbid deleting): it is
  // not the host's loaded copy, and the next pass (a switch-off included) reads the notes from the disk again, never writes this over them.
  loaded_ = !NotesStay(*pass);
  quiet_ = std::move(pass->quiet);
  retries_ = std::move(pass->retries);
  if (!pass->memory_error && !pass->folder_unknown && !pass->off_kept) offs_applied_ = pass->offs;  // a pass that could not read the notes, or the marker, turned nothing off
  View view = view_;
  view.problem = pass->problem;
  if (pass->planned) {
    view.standings = std::move(pass->standings);
    view.ask_delete = sync::ThemesAwaitingDeletion(view.standings);
  }
  if (refuse_ || !confirm_.empty()) view.ask_delete.clear();  // answered while this pass ran
  const bool wrote = pass->wrote;
  const bool sent = pass->sent;
  // A pass that did not plan, ended with a problem, did not try every command, or saw the run broken meanwhile breaks the run itself, also when it began armed.
  const bool broke = !pass->planned || !pass->problem.empty() || !pass->finished || PartyChanged() || Cancelled(*pass) || pass->epoch != disarms_;
  if (broke) {
    Disarm();
  } else if (pass->hold && pass->all_sent && !again_) {
    // A pass planned with every theme held has completed: it planned, saved its notes and tried every command, under the party it began with. Only now deletions are
    // armed: the pass after this one may send one. Not if a look came while it ran (the folder watcher reported a change, perhaps a theme removed after the plan read the
    // folder): the next pass holds again.
    armed_ = true;
  }
  const std::optional<int64_t> due = pass->due_ms;
  Show(std::move(view));
  if (wrote && options_.wrote_themes) options_.wrote_themes.Run();
  if (sent) soon_.Start(FROM_HERE, kLookAfterCommand, base::BindOnce(&ThemeSyncHost::Look, base::Unretained(this)));
  if (due) due_.Start(FROM_HERE, base::Milliseconds(*due), base::BindOnce(&ThemeSyncHost::Look, base::Unretained(this)));
  End(/*completed=*/true);
}

void ThemeSyncHost::End(bool completed) {
  // A pass that ends in any other way than its final save (no answer, a refusal, a stop, a problem, an adoption that did not happen) breaks the run: whatever it saw is not
  // looked into one by one, and the next completed pass holds every remembered theme.
  if (!completed) Disarm();
  busy_ = false;
  if (std::exchange(again_, false)) {
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&ThemeSyncHost::Look, weak_.GetWeakPtr()));
  }
}

void ThemeSyncHost::DeleteEverywhere(std::vector<std::string> ids) {
  confirm_.insert(ids.begin(), ids.end());
  refuse_ = false;
  View view = view_;
  view.ask_delete.clear();
  Show(std::move(view));
  Look();
}

base::RepeatingClosure ThemeSyncHost::DeleteEverywhereAnswer() {
  return base::BindRepeating(&ThemeSyncHost::DeleteEverywhere, weak_.GetWeakPtr(), view_.ask_delete);
}

void ThemeSyncHost::BringBack() {
  confirm_.clear();
  refuse_ = true;
  View view = view_;
  view.ask_delete.clear();
  Show(std::move(view));
  Look();
}

}  // namespace crescent
