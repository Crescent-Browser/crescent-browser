// Copyright 2026 Crescent Authors. MIT License.
// What Settings > Advanced > Changes shows (v0.2 step 8, row 8.10), as plain texts: the rows of the list, one change with its files, what an undo would do, and what it did. Design:
// docs/plans/v0.2/step-8.md, sections 1 and 2. The browser draws these texts (chromium/crescent/settings_view.cc) and decides nothing about them.
//
// A TEXT FROM A FILE IS SHOWN AS TEXT
//   Every character that shows nothing, turns the direction of a line or is a control character is written out (code_item.h's WholeCodeText), in names and in lines. A diff is given in
//   pieces of at most kMaxDisplayChunkBytes (code_trust.h), because a label draws no more. What is cut is said where it is cut.
//
// CODE IS SHOWN WHOLE, OR IT IS LEFT
//   A step of an undo that puts back something that can run (UndoRuns) shows the complete text that comes back, also the lines that do not change, with the lines that do marked, and
//   no line is cut. Tabs, carriage returns and a missing last line end are to be seen. When that is more than fits, the step leaves its file, with a sentence: a person cannot agree to
//   what they were not shown. Nothing here approves or switches on anything: a file that an undo puts back is judged like any other edit.
//
// POSIX only, like the history. C++20, standard library only, no exceptions.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "native/core/config/config_history.h"
#include "native/core/config/config_undo.h"
#include "native/core/config/crash_note.h"

namespace crescent::config {

inline constexpr size_t kHistoryDiffLines = 400;                // of one file that runs nothing
inline constexpr size_t kHistoryLineBytes = 400;                // of one line of such a file
inline constexpr size_t kHistoryShownBytes = 200u * 1024u;      // the diffs of all such files together; after that only how many lines
inline constexpr size_t kHistoryCodeBytes = 128u * 1024u;       // the complete texts, as they are shown, of all steps together that put back what can run; after that a step leaves its file
inline constexpr size_t kHistoryBlocks = 200;                   // files in one dialog. An undo changes no more at once

// ---- The list ----

struct HistoryRow {
  uint64_t n = 0;
  int64_t at = 0;      // seconds since 1970
  std::string files;   // "keybindings.toml, 1 theme"
  std::string source;  // "a file edit"
};
// The newest `most` changes that were made in the config folder of now, the newest first. *more: there are others.
std::vector<HistoryRow> HistoryRows(const HistoryIndex& index, size_t most, bool* more);

// ---- One change, and an undo ----

struct HistoryBlock {
  HistoryBlock();
  HistoryBlock(const HistoryBlock&);
  HistoryBlock(HistoryBlock&&) noexcept;
  HistoryBlock& operator=(const HistoryBlock&);
  HistoryBlock& operator=(HistoryBlock&&) noexcept;
  ~HistoryBlock();

  std::string heading;              // "rules.toml: 1 line removed, 2 lines added"
  std::string note;                 // a sentence, or empty
  std::string warning;              // what of it can run, for a step that is marked; else empty
  std::vector<std::string> pieces;  // the diff, to be drawn one below the other
};

// The files of change `n`, each with its diff. None, with *why, when it is not kept any more.
std::vector<HistoryBlock> ViewHistoryChange(const HistoryIndex& index, uint64_t n, const HistoryTextReader& read, std::string* why);

struct UndoView {
  UndoView();
  UndoView(UndoView&&) noexcept;
  UndoView& operator=(UndoView&&) noexcept;
  ~UndoView();

  size_t changes = 0;                 // steps that write or remove. 0: there is nothing to agree to
  size_t marked = 0;                  // of them, the ones that can run something
  std::vector<HistoryBlock> plain;    // what runs nothing, and what is left
  std::vector<HistoryBlock> running;  // the marked ones that write or remove
};
// What `plan` would do. It CHANGES the plan: a step that cannot be shown leaves its file from then on. So what is carried out has to be this very plan. `read` gives the texts of the store
// that the plan was made from.
UndoView ViewUndo(UndoPlan* plan, const HistoryTextReader& read);

// "2 files put back, 1 removed, 1 left as it is."
std::string UndoSummary(const std::vector<UndoDone>& done);
// For each file one line: what happened, and where the file is that was there.
std::vector<std::string> UndoResultLines(const std::vector<UndoDone>& done);

// ---- The crash note ----

// "Changed before it" of the crash note (crash_note.h): the newest changes that were recorded before `started` (seconds since 1970: this start of the browser), the newest first, at most
// kCrashNoteChanges. What was found changed at this start is not among them: that was after the stop, or nobody knows. None ("not known") when no history can be read. `time_of` gives a time as
// this computer's clock shows it.
std::optional<std::vector<CrashNoteChange>> ChangesBeforeStart(const HistoryRead& read, int64_t started, const std::function<CrashNoteTime(int64_t at)>& time_of);

}  // namespace crescent::config
