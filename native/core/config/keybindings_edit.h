// Copyright 2026 Crescent Authors. MIT License.
// Settings > Shortcuts as a view of keybindings.toml (issue #282, PR 4): the keys in effect for a command and where each comes from, and what recording a key,
// choosing who gets it, Reset and the one-time move of the choices Settings saved before do to the file's text. Text in, text out: the browser reads and writes
// the file. The command line tool (#280) can reuse all of it.
//
// What a change writes:
//   * Only this system's section ([macos], [linux] or [windows]) is edited: never [all], which other computers may share, never a line that binds another
//     command, and never a line the browser does not take as a binding (AcceptedKeybindingLines): where a change would need that, it is refused. A line already
//     there for the same key is changed where it is.
//   * Recording a key replaces the command's keys: one line for the new key, and a "" line for each shipped or preset key it gives up. A line of this system's
//     section that added a key to the command goes; a line of [all] is left alone and covered by one in this system's section.
//   * Reset gives the command its shipped and preset keys on this system: this system's lines that bind it, and its "" lines on those keys, go; where a line of
//     [all] would still change them, a line of this system's section says otherwise ("" for a key [all] adds). A key another command's line takes stays with that
//     command.
//   * Lines of sequences and other triggers are never changed, and while sequences do not act (KeyTriggerActs) every change is made as if they were not there.
//     Once they act, a chord that starts one is the sequence's: recording it or setting its priority is refused and the move leaves a saved choice on it out. Every
//     change is still made and checked on the file as it reads beneath its sequences (ResolveKeybindingsBeneathSequences), by the same rules, so that it holds when
//     a sequence goes: a key a sequence took is given up with its command's other keys, and a key Reset gives back while a sequence has it is listed in
//     `still_taken` under the command a sequence there runs. A change that would not hold there is refused.
//   * No other command gains, loses or changes a key, except that a key given up goes back to the command it ships with. Where removing a line would hand the
//     key to a command (by [all], or by a line the browser was ignoring behind it), the line stays and says "" (or the shipped command) instead.
//   * Every line of the file that was not one the browser took from this system's section, before the change, is still there afterwards byte for byte: where an
//     edit would break that (it can make the browser take a line it did not), the change is refused.
//   * Comments are never removed: one after a removed line stays on a line of its own. Everything else is byte for byte.
//   * Every new text is resolved as the browser resolves it and compared with what the change meant, for each key. Anything else (a line past the section's
//     limit, say) is refused and nothing is written. So is a section written as an inline table, which could only be written again as a whole.
//     So is a change that would alter which sequences or other triggers act: a removed line can bring one inside the section's limit.
//
// C++20, standard library only, no exceptions, no file I/O.
#pragma once

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/keybindings_map.h"

namespace crescent::config {

enum class KeyOrigin {
  kDefault,  // shipped with Crescent
  kPreset,   // the file's preset
  kFile,     // a line of the file
};

struct CommandKey {
  KeyChord chord;
  KeyOrigin origin = KeyOrigin::kDefault;
  bool operator==(const CommandKey&) const = default;
};

// The keys that run `id` on this system, the one menus show first. `resolved` is the file as ResolveKeybindings read it.
std::vector<CommandKey> KeysInEffect(const KeybindingsResolved& resolved, Os os, std::string_view id);

// Whether the keys of `id` leave its fallback key (MacFallbackKeys) working: it has a key in effect, or a sequence is all that took one from it. Clearing or
// moving every key of a command turns its fallback off; a sequence on the first chord must not. For the browser, once sequences act.
bool KeepsFallbackKey(const KeybindingsResolved& resolved, Os os, std::string_view id);

// What a key does with this file: the id it runs, or empty when it was turned off. None when neither the file, its preset nor the shipped keys name it.
std::optional<std::string> HolderOfKey(const KeybindingsResolved& resolved, Os os, const KeyChord& chord);

// One choice Settings saved before the file was the only place for keys: it replaced every key of its command.
struct SavedKey {
  std::string id;
  std::optional<KeyChord> chord;  // none: the command was left without a key
  CommandPriority priority = CommandPriority::kBrowser;
  bool operator==(const SavedKey&) const = default;
};

struct KeybindingsChange {
  enum class Kind {
    kMoveSaved,  // `saved` and `left_out`: the one-time move, which puts a comment above the lines it adds. That it ran is the caller's to remember.
    kRecord,     // `id` gets `chord` in place of its keys; no chord: it keeps none
    kPriority,   // the line of `chord`, which runs `id`, says `priority`
    kReset,      // `id` goes back to its shipped and preset keys
    kResetAll,   // so does every command of the registry
  };
  Kind kind = Kind::kMoveSaved;
  std::string id;
  std::optional<KeyChord> chord;
  std::optional<CommandPriority> priority;  // kRecord: written on the line when set. kPriority: needed.
  // kRecord: keys the system or text editing use. Refused, unless the file or the shipped keys say something about them.
  std::vector<KeyChord> system_keys;
  // kMoveSaved: the choices to move. Where the file already has a line for a choice's key, the line wins.
  std::vector<SavedKey> saved;
  std::vector<std::string> left_out;  // kMoveSaved: sentences for choices that could not be read, listed with `skipped`
};

struct TakenKey {
  KeyChord chord;
  std::string id;  // empty: the system or text editing has it
  bool operator==(const TakenKey&) const = default;
};

struct KeybindingsChanged {
  bool ok = false;
  bool changed = false;               // false: there is nothing to write (and no file is made for it)
  std::string text;                   // ok and changed: the new text of the file
  std::string problem;                // !ok: why, as one sentence
  std::optional<TakenKey> taken;      // !ok: the key belongs to something else
  std::vector<TakenKey> still_taken;  // kReset: shipped or preset keys of the command that a line of the file gives to another
  // `left_out`, what of `saved` was not moved, and the keys a line of the file leaves a moved command with beyond its choice; one sentence each
  std::vector<std::string> skipped;
};

// What came of writing a change to the file (the browser's ConfigService::ChangeKeybindings).
struct KeybindingsSaved {
  bool ok = false;      // the file holds the change, or there was nothing to write
  std::string message;  // why not, as one sentence
  std::optional<TakenKey> taken;
  std::vector<TakenKey> still_taken;
  std::vector<std::string> skipped;  // also listed in config-status.json
  bool changed = false;              // there was (or, for a plan, is) something to write
  bool replaced = false;             // the file took the new text, even when reading it back then failed
  bool file_changed = false;         // !ok: nothing was written because the file was no longer the text the change was made from
  std::string from;                  // the text the change was made from, and the one it gives, as ConfigService's KeybindingsHash names them
  std::string to;
};

// ---- The one-time move, step by step ----
// The move of the saved choices is remembered in a record of its own, outside the person's file and the browser's preferences, so that a stop between any two
// steps is told apart at the next try. The browser keeps it as "Shortcuts Move.json" in its data folder.

inline constexpr size_t kMaxMoveNotes = 50;       // sentences a record keeps
inline constexpr size_t kMaxMoveNoteBytes = 300;  // of each

struct ShortcutsMoveRecord {
  std::string from;  // the file the move was planned from, and the one it writes, as ConfigService's KeybindingsHash names them
  std::string to;
  bool done = false;
  std::vector<std::string> notes = {};  // what the plan left out (its `skipped`), for the try that only records the write
  bool operator==(const ShortcutsMoveRecord&) const = default;
};

// What the move does to the disk. The caller runs one move at a time, with no other change of the file in between.
class ShortcutsMoveSteps {
 public:
  // False: there is a record and it cannot be read. `record` stays empty when there is none.
  virtual bool ReadRecord(std::optional<ShortcutsMoveRecord>* record) = 0;
  // True only when the record is on disk as given.
  virtual bool WriteRecord(const ShortcutsMoveRecord& record) = 0;
  // The file as it is now, named as in a record; none when it cannot be read.
  virtual std::optional<std::string> HashKeys() = 0;
  // What the move (Kind::kMoveSaved) would write now. Writes nothing.
  virtual KeybindingsSaved Plan() = 0;
  // Writes it, only while the file is still `from`.
  virtual KeybindingsSaved Write(const std::string& from) = 0;

 protected:
  ~ShortcutsMoveSteps() = default;
};

// ok: the move is done, now or before, and the record says so: the caller may forget the saved choices and change the file. Otherwise the choices are to be
// kept and the file left alone until a later try is ok.
//
// `left_out` is KeybindingsChange::left_out, the choices that could not be read. The answer's `skipped` is what to say of the move, also where it is not ok
// because only the record of its end failed.
//
// A first try plans, writes the record, writes the file and marks the record done. A try that finds a record that is not done writes only where the file is
// still the record's `from`; any other text (the write landed, or the person saved since) marks it done without writing. Where that text is the record's `to`
// the answer is `replaced` and its `skipped` is the record's `notes`; else it says the choices were not moved, and lists `left_out`. A write refused because the file changed is
// judged the same way, by the file read again: where it is still `from` (only its time or the like changed) or cannot be read, the record stays not done. A
// record is never removed, and its `from`, `to` and `notes` never change: after a write that failed, too, only the file it was planned from is written.
KeybindingsSaved RunShortcutsMove(ShortcutsMoveSteps& steps, const std::vector<std::string>& left_out = {});

// `existing` is keybindings.toml as it is on disk; none: there is no file, and a new one starts with Crescent's header (NewFileHeader). `entry_ids` are the ids
// of commands.jsonc's entries. A file that does not parse, or that is written in a way a single key cannot be changed in, is refused and never repaired.
KeybindingsChanged ChangeKeybindings(const std::optional<std::string>& existing, Os os, std::span<const std::string> entry_ids, const KeybindingsChange& change);

}  // namespace crescent::config
