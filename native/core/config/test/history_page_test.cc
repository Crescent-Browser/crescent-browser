// Copyright 2026 Crescent Authors. MIT License.
// Tests for what Settings > Advanced > Changes shows (v0.2 step 8, row 8.10): the rows, a change and an undo as texts, text from files that cannot act on the page, code that is shown whole
// or left, and what an undo says it did. Real files, in a temporary folder.
#include "native/core/config/history_page.h"

#include <algorithm>
#include <string>
#include <vector>

#include "native/core/config/code_trust.h"
#include "native/core/config/config_history.h"
#include "native/core/config/config_undo.h"
#include "native/core/config/test/config_history_testing.h"

using namespace history_test;

namespace {

HistoryTextReader ReaderOf(const Place& place) {
  return [data = place.data](const HistoryVersion& version) { return ReadHistoryVersion(data, version); };
}

struct Shown {
  Shown() : recorder(place.data, place.config) {}
  uint64_t Record(int64_t now = Now()) {
    const HistoryRecorded done = recorder.Record(HistoryMoment::kReload, now);
    Check(done.recorded, "page: recorded: " + done.why);
    return done.changes.empty() ? 0 : done.changes.back();
  }
  std::vector<HistoryBlock> Change(uint64_t n) {
    why.clear();
    return ViewHistoryChange(ReadHistory(place.data).index, n, ReaderOf(place), &why);
  }
  UndoPlan Plan(uint64_t n, UndoKind kind) const { return PlanUndo(ReadHistory(place.data).index, n, kind, place.config, LookAtConfigFolder(place.config), ReaderOf(place)); }
  Place place;
  HistoryRecorder recorder;
  std::string why;
};

std::string Text(const HistoryBlock& block) {
  std::string out;
  for (const std::string& piece : block.pieces) out += piece + "\n";
  return out;
}
const HistoryBlock* Find(const std::vector<HistoryBlock>& blocks, const std::string& start) {
  const auto found = std::find_if(blocks.begin(), blocks.end(), [&](const HistoryBlock& block) { return block.heading.starts_with(start); });
  return found == blocks.end() ? nullptr : &*found;
}
const UndoStep* StepOf(const UndoPlan& plan, const std::string& path) {
  const auto found = std::find_if(plan.steps.begin(), plan.steps.end(), [&](const UndoStep& step) { return step.path == path; });
  return found == plan.steps.end() ? nullptr : &*found;
}
std::string Lines(size_t count, const std::string& word) {
  std::string out;
  for (size_t i = 0; i < count; ++i) out += "# " + word + " " + std::to_string(i) + "\n";
  return out;
}

void TestRows() {
  Shown shown;
  shown.place.Put("settings.toml", "[look]\n");
  shown.Record();
  bool more = true;
  Check(HistoryRows(ReadHistory(shown.place.data).index, 10, &more).empty() && !more, "rows: the first look is no change");
  shown.place.Put("keybindings.toml", "[all]\n");
  shown.place.Put("themes/nord/theme.toml", "name = \"Nord\"\n");
  shown.place.Put("themes/nord/colors.toml", "# colours\n");
  const uint64_t first = shown.Record(Now() + 1);
  shown.recorder.NoteWrite("settings.toml", std::string("[look]\n# b\n"), HistorySource::kSettings);
  shown.place.Put("settings.toml", "[look]\n# b\n");
  const uint64_t second = shown.Record(Now() + 2);
  const std::vector<HistoryRow> rows = HistoryRows(ReadHistory(shown.place.data).index, 10, &more);
  Check(rows.size() == 2 && !more, "rows: two changes");
  if (rows.size() == 2) {
    Check(rows[0].n == second && rows[1].n == first && rows[0].at == Now() + 2, "rows: the newest first");
    Equal(rows[0].files + " / " + rows[0].source, "settings.toml / Settings", "rows: what Settings wrote");
    Equal(rows[1].files + " / " + rows[1].source, "keybindings.toml, 1 theme / a file edit", "rows: two files of a theme are one theme");
  }
  Check(HistoryRows(ReadHistory(shown.place.data).index, 1, &more).size() == 1 && more, "rows: there are others");

  // Another config folder: what was changed in the old one is not listed.
  Place other;
  other.Put("settings.toml", "[look]\n# c\n");
  HistoryRecorder there(shown.place.data, other.config);
  Check(there.Record(HistoryMoment::kReload, Now() + 3).new_base, "rows: another folder is a new start");
  Check(HistoryRows(ReadHistory(shown.place.data).index, 10, &more).empty() && !more, "rows: the changes of another folder are not listed");
  const auto known = ChangesBeforeStart(ReadHistory(shown.place.data), Now() + 100, [](int64_t) { return CrashNoteTime(); });
  Check(known && known->empty(), "rows: nor are they in a crash note");
}

void TestChange() {
  Shown shown;
  shown.place.Put("rules.toml", "a = 1\nb = 2\n");
  shown.place.Put("downloads.toml", "# gone\n");
  shown.Record();
  shown.place.Put("rules.toml", "a = 1\nb = 3\n");
  shown.place.Put("links.toml", SecretText());
  shown.place.Put("menus.toml", "# new\n");
  shown.place.Drop("downloads.toml");
  const uint64_t n = shown.Record();
  const std::vector<HistoryBlock> blocks = shown.Change(n);
  Check(blocks.size() == 4 && shown.why.empty(), "change: four files");
  const HistoryBlock* rules = Find(blocks, "rules.toml: changed, 1 line removed, 1 line added");
  Check(rules && Has(Text(*rules), "-b = 2\n+b = 3\n") && rules->note.empty() && rules->warning.empty(), "change: the diff");
  Check(Find(blocks, "menus.toml: new, 0 lines removed, 1 line added") != nullptr, "change: a new file");
  Check(Find(blocks, "downloads.toml: removed, 1 line removed, 0 lines added") != nullptr, "change: a file that is gone");
  const HistoryBlock* links = Find(blocks, "links.toml: new");
  Check(links && links->pieces.empty() && Has(links->note, "it looks like it holds a secret") && !Has(links->note, Token()), "change: a file that is held says why, and shows nothing");
  Check(shown.Change(n + 7).empty() && !shown.why.empty(), "change: one that is not kept says so");
}

// A file cannot act on the page: no control character, no direction mark, no line without an end, and no diff without one.
void TestHostileText() {
  Shown shown;
  shown.place.Put("rules.toml", "# a\n");
  shown.Record();
  const std::string hostile = "# \x1b[31m red \xE2\x80\xAE" "evil \xE2\x80\x8B zero \x07\ttab\n";
  shown.place.Put("rules.toml", "# a\n" + hostile + "# " + std::string(100000, 'x') + "\n");
  shown.place.Put("menus.toml", Lines(3000, "line"));
  shown.place.Put("scripts/a\xE2\x80\xAEhs.b", "# a\n");
  const uint64_t n = shown.Record();
  const std::vector<HistoryBlock> blocks = shown.Change(n);
  for (const HistoryBlock& block : blocks) {
    Check(block.pieces.size() < 20, "hostile: few pieces");
    for (const std::string& piece : block.pieces) {
      Check(piece.size() <= kMaxDisplayChunkBytes, "hostile: a piece is one that a label draws");
      Check(std::none_of(piece.begin(), piece.end(), [](char c) { return (static_cast<unsigned char>(c) < 0x20 && c != '\n') || c == 0x7F; }), "hostile: no control character");
      Check(!Has(piece, "\xE2\x80\xAE") && !Has(piece, "\xE2\x80\x8B"), "hostile: nothing that turns a line or shows nothing");
    }
  }
  Check(Find(blocks, "scripts/a\\u{202E}hs.b: new") != nullptr, "hostile: a name too is written out");
  const HistoryBlock* rules = Find(blocks, "rules.toml");
  Check(rules && Has(Text(*rules), "\\u{1B}[31m red \\u{202E}evil \\u{200B} zero \\u{7}    tab"), "hostile: what was there is written out");
  Check(rules && Has(Text(*rules), " more bytes in this line)") && Text(*rules).size() < 2000, "hostile: a long line is cut, and says so");
  const HistoryBlock* menus = Find(blocks, "menus.toml");
  const std::string long_diff = menus ? Text(*menus) : std::string();
  Check(Has(long_diff, " more lines") && std::count(long_diff.begin(), long_diff.end(), '\n') <= 402, "hostile: a long diff is cut, and says so");
}

void TestManyFiles() {
  Shown shown;
  shown.place.Put("settings.toml", "# a\n");
  shown.Record();
  for (int i = 0; i < 230; ++i) shown.place.Put("modes/m" + std::to_string(1000 + i) + ".toml", Lines(150, "a longer line of this mode, number"));
  const uint64_t n = shown.Record();
  const std::vector<HistoryBlock> blocks = shown.Change(n);
  Check(blocks.size() == kHistoryBlocks + 1 && blocks.back().heading == "and 30 files more", "many: the rest is counted");
  size_t bytes = 0;
  for (const HistoryBlock& block : blocks) bytes += Text(block).size();
  Check(bytes <= kHistoryShownBytes + 4096, "many: the texts together are bounded");
  Check(std::ranges::any_of(blocks, [](const HistoryBlock& block) { return Has(block.note, "too much to show"); }), "many: and it is said");

  UndoPlan plan = shown.Plan(n, UndoKind::kThisChange);
  const UndoView view = ViewUndo(&plan, ReaderOf(shown.place));
  Check(view.changes == kHistoryBlocks, "many: an undo changes no more than it shows");
  Check(static_cast<size_t>(std::ranges::count(plan.steps, UndoAction::kLeave, &UndoStep::action)) == 230 - kHistoryBlocks, "many: the plan itself leaves the others");
}

void TestUndoView() {
  Shown shown;
  shown.place.Put("rules.toml", "# one\n");
  shown.place.Put("menus.toml", "# one\n");
  shown.place.Put("hooks/startup", "#!/bin/sh\necho one\n");
  shown.Record();
  shown.place.Put("rules.toml", "# two\n");
  shown.place.Put("menus.toml", "# two\n");
  shown.place.Put("hooks/startup", "#!/bin/sh\necho two\n");
  const uint64_t n = shown.Record();
  shown.place.Put("menus.toml", "# three\n");
  shown.Record();
  UndoPlan plan = shown.Plan(n, UndoKind::kThisChange);
  Check(plan.ok, "undo: planned: " + plan.why);
  const UndoView view = ViewUndo(&plan, ReaderOf(shown.place));
  Check(view.changes == 2 && view.marked == 1 && view.running.size() == 1 && view.plain.size() == 2, "undo: what can run something is apart");
  const HistoryBlock* rules = Find(view.plain, "rules.toml: goes back, 1 line removed, 1 line added");
  Check(rules && Has(Text(*rules), "-# two\n+# one\n"), "undo: the diff is from now to then");
  Check(Find(view.plain, "menus.toml was edited since") != nullptr, "undo: a file that is left says why");
  const HistoryBlock* hook = Find(view.running, "hooks/startup: goes back");
  Check(hook && !hook->warning.empty() && Has(Text(*hook), "-echo two\n+echo one\n"), "undo: the code is shown");

  // What an undo would put away has to be seen.
  UndoPlan unseen = shown.Plan(n, UndoKind::kThisChange);
  const UndoStep* step = StepOf(unseen, "rules.toml");
  const HistoryVersion now = step ? step->now : HistoryVersion();
  const UndoView without = ViewUndo(&unseen, [&](const HistoryVersion& version) { return version == now ? HistoryText() : ReadHistoryVersion(shown.place.data, version); });
  step = StepOf(unseen, "rules.toml");
  Check(without.changes == 1 && step && step->action == UndoAction::kLeave && Find(without.plain, "rules.toml is left as it is: what is there now cannot be shown") != nullptr,
        "undo: what is there cannot be shown, so it stays");
}

// Code is shown whole, or it is left: also far behind the bounds of other files, and in one long line.
void TestCodeWholeOrLeft() {
  const std::string end = "echo the end\n";
  Shown shown;
  shown.place.Put("hooks/startup", "#!/bin/sh\n" + Lines(900, "long") + ": " + std::string(5000, 'y') + "\n" + end);
  shown.place.Put("scripts/big", "#!/bin/sh\n" + Lines(20000, "big") + end);
  shown.Record();
  shown.place.Put("hooks/startup", "#!/bin/sh\n");
  shown.place.Put("scripts/big", "#!/bin/sh\n");
  const uint64_t n = shown.Record();
  UndoPlan plan = shown.Plan(n, UndoKind::kThisChange);
  const UndoStep* before = StepOf(plan, "scripts/big");
  Check(before && before->action == UndoAction::kWrite, "code: the plan would write it");
  const UndoView view = ViewUndo(&plan, ReaderOf(shown.place));
  const HistoryBlock* hook = Find(view.running, "hooks/startup");
  Check(hook && Has(Text(*hook), "+# long 899\n") && Has(Text(*hook), "+" + end) && !Has(Text(*hook), "more"), "code: shown to its end");
  size_t ys = 0;
  if (hook) {
    for (const std::string& piece : hook->pieces) ys += static_cast<size_t>(std::count(piece.begin(), piece.end(), 'y'));
  }
  Check(ys == 5000, "code: a long line is not cut");
  const UndoStep* big = StepOf(plan, "scripts/big");
  Check(big && big->action == UndoAction::kLeave && big->text.empty() && !big->sentence.empty(), "code: what cannot be shown is left, in the plan itself");
  Check(Find(view.plain, "scripts/big is left as it is: it can run something, and it is too long") != nullptr, "code: and that is said");
  Check(view.changes == 1 && view.marked == 1, "code: it is not counted");

  // To take code away, nothing has to be read.
  Shown other;
  other.Record();
  other.place.Put("settings.toml", "# a\n");
  other.Record();
  other.place.Put("scripts/big", "#!/bin/sh\n" + Lines(20000, "big") + end);
  UndoPlan remove = other.Plan(other.Record(), UndoKind::kThisChange);
  const UndoView gone = ViewUndo(&remove, ReaderOf(other.place));
  Check(gone.marked == 1 && Find(gone.running, "scripts/big: is removed") != nullptr, "code: a large file can be taken away");
}

// The complete text that comes back is shown and counted, and not only what changes in it.
void TestCodeWithItsUnchangedPart() {
  const std::string part = Lines(8000, "a line that stays"), fits = Lines(900, "a line that stays");
  Check(part.size() > 190000 && part.size() < kMaxHistoryFileBytes, "unchanged: the long part is longer than what is shown");
  Shown shown;
  shown.place.Put("hooks/startup", "#!/bin/sh\n" + part + "echo one\n");
  shown.place.Put("scripts/fits", "#!/bin/sh\n" + fits + "echo one\n");
  shown.Record();
  shown.place.Put("hooks/startup", "#!/bin/sh\n" + part + "echo two\n");
  shown.place.Put("scripts/fits", "#!/bin/sh\n" + fits + "echo two\n");
  const uint64_t n = shown.Record();
  UndoPlan plan = shown.Plan(n, UndoKind::kThisChange);
  const UndoView view = ViewUndo(&plan, ReaderOf(shown.place));
  const UndoStep* hook = StepOf(plan, "hooks/startup");
  Check(hook && hook->action == UndoAction::kLeave && hook->text.empty() && Find(view.running, "hooks/startup") == nullptr, "unchanged: a hook of which one line changes, and that is too long to be shown whole, is left");
  const HistoryBlock* script = Find(view.running, "scripts/fits: goes back, 1 line removed, 1 line added");
  const std::string text = script ? Text(*script) : std::string();
  Check(Has(text, " #!/bin/sh\n # a line that stays 0\n") && Has(text, " # a line that stays 450\n") && Has(text, " # a line that stays 899\n-echo two\n+echo one\n"), "unchanged: one that fits is shown from its first line to its last");

  // Two of which each would fit, and not both.
  Shown two;
  const std::string half = Lines(4000, "a line that stays");
  for (const char* file : {"scripts/a", "scripts/b"}) two.place.Put(file, half + "echo one\n");
  two.Record();
  for (const char* file : {"scripts/a", "scripts/b"}) two.place.Put(file, half + "echo two\n");
  UndoPlan both = two.Plan(two.Record(), UndoKind::kThisChange);
  const UndoView seen = ViewUndo(&both, ReaderOf(two.place));
  const UndoStep *a = StepOf(both, "scripts/a"), *b = StepOf(both, "scripts/b");
  Check(seen.changes == 1 && a && b && a->action == UndoAction::kWrite && b->action == UndoAction::kLeave, "unchanged: what is shown of all of them together is counted");
}

// Tabs, carriage returns and the end of the last line can be seen, and a change of only these is marked.
void TestCodeLineEnds() {
  struct Row {
    std::string then, now, shown, heading;
  };
  const std::vector<Row> rows = {
      {"a\tb\n", "a    b\n", "-a    b\n+a\xE2\x86\x92   b\n", "1 line removed, 1 line added"},
      {"a\r\nb\n", "a\nb\n", "-a\n+a\\u{D}\n b\n", "1 line removed, 1 line added"},
      {"a\\\xE2\x86\x92 b\xE2\x86\x92\n", "\n", "-\n+a\\\\\\u{2192} b\\u{2192}\n", "1 line removed, 1 line added"},
      {"a\nb", "a\nb\n", " a\n b\n+\xE2\x86\x92| no line end after the last line\n", "0 lines removed, 1 line added"},
  };
  for (const Row& row : rows) {
    Shown shown;
    shown.place.Put("hooks/startup", row.then);
    shown.Record();
    shown.place.Put("hooks/startup", row.now);
    UndoPlan plan = shown.Plan(shown.Record(), UndoKind::kThisChange);
    const UndoView view = ViewUndo(&plan, ReaderOf(shown.place));
    const HistoryBlock* hook = Find(view.running, "hooks/startup: goes back, " + row.heading);
    Check(hook && Has(Text(*hook), row.shown), "line ends: marked: " + row.shown + "\n  got: " + (hook ? Text(*hook) : "none"));
  }
  // What shows nothing and the text that it is written out as are two texts here, the signs of this view among them: each pair is shown as a change.
  const std::string arrow = "\xE2\x86\x92";
  for (const auto& [then, now] : std::vector<std::pair<std::string, std::string>>{
           {"a\r\n", "a\\u{D}\n"}, {"a\tb\n", "a" + arrow + "   b\n"}, {arrow + "\n", "\\u{2192}\n"}, {"\\" + arrow + "\n", "\\\\u{2192}\n"}, {"\\" + arrow + "\n", "\\u{2192}\n"}, {"\\\\" + arrow + "\n", "\\" + arrow + "\n"}, {"\\\t\n", "\\" + arrow + "   \n"},
           {"a", "a\n" + arrow + "| no line end after the last line\n"}, {"a", "a\n\\ no line end after the last line\n"}}) {
    Shown shown;
    shown.place.Put("hooks/startup", then);
    shown.Record();
    shown.place.Put("hooks/startup", now);
    UndoPlan plan = shown.Plan(shown.Record(), UndoKind::kThisChange);
    const UndoView view = ViewUndo(&plan, ReaderOf(shown.place));
    Check(view.running.size() == 1 && Has(Text(view.running[0]), "\n-") && Has(Text(view.running[0]), "\n+"), "line ends: two texts that would look the same: " + now + (view.running.empty() ? "" : Text(view.running[0])));
  }
}

void TestDone() {
  Equal(UndoSummary({}), "Nothing was changed.", "done: nothing");
  UndoDone written, removed, left;
  written.path = "rules.toml";
  written.what = UndoDone::What::kWritten;
  written.kept_as = "config-backups/replaced/rules.toml/x/rules.toml";
  removed.path = "menus.toml";
  removed.what = UndoDone::What::kRemoved;
  removed.set_aside = "config-backups/saves/x";
  left.path = "a.toml";
  left.sentence = "a.toml was \x1b edited.";
  const std::vector<UndoDone> done = {left, written, removed};
  Equal(UndoSummary(done), "1 file put back, 1 file removed, 1 file left as it is.", "done: the summary");
  const std::vector<std::string> lines = UndoResultLines(done);
  Check(lines.size() == 3, "done: a line for each");
  if (lines.size() == 3) {
    Equal(lines[0], "rules.toml was put back. The file that was there is config-backups/replaced/rules.toml/x/rules.toml.", "done: where the old file is");
    Equal(lines[1], "menus.toml was removed. Kept beside it: config-backups/saves/x.", "done: what was set aside");
    Equal(lines[2], "a.toml was \\u{1B} edited.", "done: why a file was left, as text");
  }
}

void TestCrashNote() {
  const auto time_of = [](int64_t at) { return CrashNoteTime{2027, 1, 2, 3, static_cast<int>(at - Now())}; };
  Shown shown;
  Check(!ChangesBeforeStart(ReadHistory(shown.place.data), Now() + 100, time_of), "crash note: with no history it is not known");
  shown.place.Put("rules.toml", "# 0\n");
  shown.Record();
  const auto none = ChangesBeforeStart(ReadHistory(shown.place.data), Now() + 100, time_of);
  Check(none && none->empty(), "crash note: nothing was changed");
  for (int i = 1; i <= 14; ++i) {
    shown.place.Put(i == 12 ? "menus.toml" : "rules.toml", "# " + std::to_string(i) + "\n");
    shown.Record(Now() + i);
  }
  const auto changes = ChangesBeforeStart(ReadHistory(shown.place.data), Now() + 13, time_of);
  Check(changes && changes->size() == kCrashNoteChanges, "crash note: the newest ten");
  if (changes && !changes->empty()) {
    Check(changes->front().when.minute == 12 && changes->front().files == std::vector<std::string>{"menus.toml"} && changes->front().source == CrashNoteSource::kFileEdit,
          "crash note: from the last one before the start");
  }
}

}  // namespace

int main() {
  return RunTests("history-page", [] {
    TestRows();
    TestChange();
    TestHostileText();
    TestManyFiles();
    TestUndoView();
    TestCodeWholeOrLeft();
    TestCodeWithItsUnchangedPart();
    TestCodeLineEnds();
    TestDone();
    TestCrashNote();
  });
}
