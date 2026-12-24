// Copyright 2026 Crescent Authors. MIT License.
// What Settings shows of the history of the config folder. See history_page.h.
#include "native/core/config/history_page.h"

#include <algorithm>
#include <limits>
#include <optional>
#include <string_view>
#include <utility>

#include "native/core/config/code_item.h"
#include "native/core/config/code_trust.h"
#include "native/core/config/reset.h"

namespace crescent::config {

HistoryBlock::HistoryBlock() = default;
HistoryBlock::HistoryBlock(const HistoryBlock&) = default;
HistoryBlock::HistoryBlock(HistoryBlock&&) noexcept = default;
HistoryBlock& HistoryBlock::operator=(const HistoryBlock&) = default;
HistoryBlock& HistoryBlock::operator=(HistoryBlock&&) noexcept = default;
HistoryBlock::~HistoryBlock() = default;

UndoView::UndoView() = default;
UndoView::UndoView(UndoView&&) noexcept = default;
UndoView& UndoView::operator=(UndoView&&) noexcept = default;
UndoView::~UndoView() = default;

namespace {

using Kind = HistoryVersion::Kind;

constexpr size_t kNoBound = std::numeric_limits<size_t>::max();
constexpr std::string_view kArrow = "\xE2\x86\x92";

std::string Files(size_t count) { return std::to_string(count) + (count == 1 ? " file" : " files"); }

// A diff's text for the screen: tabs as spaces, what shows nothing written out, and with `most` each line cut there, which its end says.
std::string ShownDiff(std::string_view diff, size_t most) {
  std::string out;
  for (size_t pos = 0; pos < diff.size();) {
    size_t end = diff.find('\n', pos);
    if (end == std::string_view::npos) end = diff.size();
    std::string line;
    for (const char c : diff.substr(pos, end - pos)) {
      if (c == '\t') {
        line += "    ";
      } else {
        line.push_back(c);
      }
    }
    line = WholeCodeText(line);
    if (line.size() > most) {
      size_t at = most;
      while (at > 0 && (static_cast<unsigned char>(line[at]) & 0xC0) == 0x80) --at;
      const size_t cut = line.size() - at;
      line.resize(at);
      line += "\xE2\x80\xA6 (" + std::to_string(cut) + " more bytes in this line)";
    }
    out += line;
    out.push_back('\n');
    pos = end + 1;
  }
  return out;
}

// Code for the screen, with nothing cut, in which two different texts never look the same (code_item.h's ExactCodeText). A tab is an arrow and three spaces, and a last line without an end
// says so behind an arrow too. So an arrow of the text itself is written out as a mark, like a carriage return and everything else that shows nothing.
std::string ShownCode(std::string_view code) {
  std::string out;
  for (size_t pos = 0; pos < code.size();) {
    const size_t end = code.find('\n', pos);
    std::string_view line = code.substr(pos, end == std::string_view::npos ? end : end - pos);
    while (true) {
      const size_t tab = line.find('\t'), arrow = line.find(kArrow), at = std::min(tab, arrow);
      out += ExactCodeText(line.substr(0, at));
      if (at == std::string_view::npos) break;
      if (tab < arrow) {
        out += std::string(kArrow) + "   ";
        line.remove_prefix(tab + 1);
      } else {
        const size_t last = out.find_last_not_of('\\');  // each backslash right before a mark is there twice
        out.append(out.size() - (last == std::string::npos ? 0 : last + 1), '\\');
        out += "\\u{2192}";
        line.remove_prefix(arrow + kArrow.size());
      }
    }
    out += "\n";
    if (end == std::string_view::npos) {
      out += std::string(kArrow) + "| no line end after the last line\n";
      break;
    }
    pos = end + 1;
  }
  return out;
}

std::vector<std::string> Pieces(std::string_view shown) {
  std::vector<std::string> pieces;
  for (DisplayChunk& chunk : ChunkForDisplay(shown, kMaxDisplayChunkBytes)) {
    if (!chunk.text.empty() && chunk.text.back() == '\n') chunk.text.pop_back();
    pieces.push_back(std::move(chunk.text));
  }
  return pieces;
}

// The text of a version; an absent one is empty. None, with *why, when it cannot be had.
std::optional<std::string> TextOf(const HistoryVersion& version, const HistoryTextReader& read, std::string* why) {
  if (version.kind == Kind::kAbsent) return std::string();
  if (version.kind == Kind::kHeld) {
    *why = std::string("Its text is not kept: ") + HistoryHeldText(version.held) + ".";
    return std::nullopt;
  }
  HistoryText text = read(version);
  if (text.status == HistoryText::Status::kOk) return std::move(text.text);
  *why = "Its text cannot be shown: " + (text.why.empty() ? std::string("it is not kept any more") : WholeCodeText(text.why)) + ".";
  return std::nullopt;
}

const char* WhatChanged(const HistoryVersion& before, const HistoryVersion& after) {
  if (before.kind == Kind::kAbsent) return "new";
  return after.kind == Kind::kAbsent ? "removed" : "changed";
}

// The diff of a file that runs nothing. `*room` is what may still be shown in this dialog.
void AddDiff(const std::string& before, const std::string& after, size_t* room, HistoryBlock* block) {
  const LineDiff diff = DiffLines(before, after, "before", "after", kHistoryDiffLines);
  if (diff.text.empty()) return;  // an empty file
  block->heading += ", " + DiffSummary(diff);
  const std::string shown = ShownDiff(diff.text, kHistoryLineBytes);
  if (shown.size() > *room) {
    block->note = "There is too much to show at once, so the lines of this file are not shown.";
    return;
  }
  *room -= shown.size();
  block->pieces = Pieces(shown);
}

}  // namespace

std::vector<HistoryRow> HistoryRows(const HistoryIndex& index, size_t most, bool* more) {
  *more = false;
  std::vector<HistoryRow> rows;
  const std::vector<HistoryLine>& lines = index.lines();
  for (auto line = lines.rbegin(); line != lines.rend(); ++line) {
    if (line->base) continue;
    if (!index.InNewestFolder(line->n)) break;  // what is older was made in another folder too, or cannot be undone from here
    if (rows.size() == most) {
      *more = true;
      break;
    }
    std::vector<std::string> paths;
    for (const HistoryFile& file : line->files) paths.push_back(file.path);
    rows.push_back({line->n, line->at, WholeCodeText(CrashNoteFilesText(paths)), HistorySourceText(line->source)});
  }
  return rows;
}

std::vector<HistoryBlock> ViewHistoryChange(const HistoryIndex& index, uint64_t n, const HistoryTextReader& read, std::string* why) {
  std::vector<HistoryBlock> blocks;
  const HistoryLine* change = index.Change(n);
  if (change == nullptr) {
    *why = "This change is not kept any more.";
    return blocks;
  }
  size_t room = kHistoryShownBytes;
  for (const HistoryFile& file : change->files) {
    HistoryBlock block;
    if (blocks.size() == kHistoryBlocks) {
      block.heading = "and " + Files(change->files.size() - kHistoryBlocks) + " more";
      blocks.push_back(std::move(block));
      break;
    }
    block.heading = WholeCodeText(file.path) + ": " + WhatChanged(file.before, file.after);
    if (file.before.kind == Kind::kMod || file.after.kind == Kind::kMod) {
      block.note = "Crescent keeps no text of a mod, only that something in it changed.";
    } else {
      const std::optional<std::string> before = TextOf(file.before, read, &block.note);
      const std::optional<std::string> after = before ? TextOf(file.after, read, &block.note) : std::nullopt;
      if (before && after) AddDiff(*before, *after, &room, &block);
    }
    blocks.push_back(std::move(block));
  }
  return blocks;
}

UndoView ViewUndo(UndoPlan* plan, const HistoryTextReader& read) {
  UndoView view;
  size_t room = kHistoryShownBytes, code_room = kHistoryCodeBytes, left_unsaid = 0;
  const auto leave = [](UndoStep* step, const std::string& reason) {
    step->action = UndoAction::kLeave;
    step->why = UndoWhy::kUnknown;
    step->sentence = step->path + " is left as it is: " + reason;
    step->text.clear();
  };
  for (UndoStep& step : plan->steps) {
    HistoryBlock block;
    const bool marked = step.runs != UndoRuns::kNothing;
    if (step.action != UndoAction::kLeave && view.changes == kHistoryBlocks) {
      leave(&step, "this undo is about more files than can be shown at once. Undo it again for the others.");
    }
    if (step.action != UndoAction::kLeave) {
      std::string why;
      const std::optional<std::string> now = TextOf(step.now, read, &why);
      if (!now) {
        leave(&step, "what is there now cannot be shown.");
      } else {
        block.heading = WholeCodeText(step.path) + (step.action == UndoAction::kRemove ? ": is removed" : step.now.kind == Kind::kAbsent ? ": comes back" : ": goes back");
        if (marked && step.action == UndoAction::kWrite) {
          // The complete text that comes back, every line of it, with the lines that change marked.
          const LineDiff diff = DiffLines(ShownCode(*now), ShownCode(step.text), "now", "after the undo", kNoBound, /*whole=*/true);
          if (diff.text.size() > code_room) {
            leave(&step, "it can run something, and it is too long to be shown here in full.");
          } else {
            code_room -= diff.text.size();
            if (!diff.text.empty()) block.heading += ", " + DiffSummary(diff);
            block.pieces = Pieces(diff.text);
          }
        } else {
          AddDiff(*now, step.text, &room, &block);
        }
      }
    }
    if (step.action == UndoAction::kLeave) {
      block = HistoryBlock();
      block.heading = WholeCodeText(step.sentence);
      if (view.plain.size() >= 2 * kHistoryBlocks) {
        ++left_unsaid;
      } else {
        view.plain.push_back(std::move(block));
      }
      continue;
    }
    ++view.changes;
    if (!marked) {
      view.plain.push_back(std::move(block));
      continue;
    }
    ++view.marked;
    block.warning = step.runs == UndoRuns::kCode ? "This is code that Crescent or a page can run."
                                                 : "This file can name a program or a mod, or switch a script on.";
    view.running.push_back(std::move(block));
  }
  if (left_unsaid != 0) {
    HistoryBlock block;
    block.heading = Files(left_unsaid) + " more " + (left_unsaid == 1 ? "is left as it is." : "are left as they are.");
    view.plain.push_back(std::move(block));
  }
  return view;
}

std::string UndoSummary(const std::vector<UndoDone>& done) {
  size_t written = 0, removed = 0, left = 0;
  for (const UndoDone& file : done) {
    written += file.what == UndoDone::What::kWritten;
    removed += file.what == UndoDone::What::kRemoved;
    left += file.what == UndoDone::What::kLeft;
  }
  std::string out;
  const auto add = [&out](const std::string& part) { out += (out.empty() ? "" : ", ") + part; };
  if (written != 0) add(Files(written) + " put back");
  if (removed != 0) add(Files(removed) + " removed");
  if (left != 0) add(Files(left) + (left == 1 ? " left as it is" : " left as they are"));
  return out.empty() ? "Nothing was changed." : out + ".";
}

std::vector<std::string> UndoResultLines(const std::vector<UndoDone>& done) {
  std::vector<std::string> lines;
  // What was written and removed first: a person looks for where their file is.
  for (const bool left : {false, true}) {
    for (const UndoDone& file : done) {
      if ((file.what == UndoDone::What::kLeft) != left) continue;
      std::string line;
      if (!left) line = file.path + (file.what == UndoDone::What::kWritten ? " was put back." : " was removed.");
      const auto add = [&line](const std::string& sentence) { line += (line.empty() ? "" : " ") + sentence; };
      if (!file.sentence.empty()) add(file.sentence);
      if (!file.kept_as.empty()) add("The file that was there is " + file.kept_as + ".");
      if (!file.set_aside.empty()) add("Kept beside it: " + file.set_aside + ".");
      lines.push_back(WholeCodeText(line));
    }
  }
  return lines;
}

std::optional<std::vector<CrashNoteChange>> ChangesBeforeStart(const HistoryRead& read, int64_t started, const std::function<CrashNoteTime(int64_t at)>& time_of) {
  if (read.status != HistoryRead::Status::kOk) return std::nullopt;
  const auto source_of = [](HistorySource source) {
    switch (source) {
      case HistorySource::kFileEdit: return CrashNoteSource::kFileEdit;
      case HistorySource::kWhileClosed: return CrashNoteSource::kWhileClosed;
      case HistorySource::kSettings: return CrashNoteSource::kSettings;
      case HistorySource::kSync: return CrashNoteSource::kSync;
      case HistorySource::kApproval: return CrashNoteSource::kApproval;
      case HistorySource::kUpdate: return CrashNoteSource::kUpdate;
      case HistorySource::kUndo: return CrashNoteSource::kUndo;
      case HistorySource::kSharedFile: return CrashNoteSource::kSharedFile;
    }
    return CrashNoteSource::kFileEdit;
  };
  std::vector<CrashNoteChange> changes;
  const std::vector<HistoryLine>& lines = read.index.lines();
  for (auto line = lines.rbegin(); line != lines.rend() && changes.size() < kCrashNoteChanges; ++line) {
    if (line->base || line->at >= started) continue;
    if (!read.index.InNewestFolder(line->n)) break;
    CrashNoteChange change;
    change.when = time_of(line->at);
    change.source = source_of(line->source);
    for (const HistoryFile& file : line->files) change.files.push_back(file.path);
    changes.push_back(std::move(change));
  }
  return changes;
}

}  // namespace crescent::config
