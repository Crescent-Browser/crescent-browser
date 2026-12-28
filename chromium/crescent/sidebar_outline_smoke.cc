// Copyright 2026 Crescent Authors. MIT License.
// Smoke for the outline model, the row list's geometry and the refresh kinds (sidebar_outline_model.h, sidebar_row_list_policy.h,
// sidebar_refresh_policy.h): which rows come, go, move or repaint between two outlines; which rows show with the folders open or
// shut; where each row of a long list is, which are built, and where the scroll stays. Standard library only.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <string>
#include <vector>

#include "row_block.h"
#include "sidebar_outline_model.h"
#include "sidebar_refresh_policy.h"
#include "sidebar_row_list_policy.h"
#include "sidebar_row_metrics.h"

namespace {
int failures = 0;
void Check(bool ok, const char* what) {
  if (!ok) {
    std::fprintf(stderr, "FAIL: %s\n", what);
    ++failures;
  }
}

using crescent::OutlineEntry;
using crescent::OutlineKind;
using crescent::OutlineOpType;

OutlineEntry Folder(const std::string& id, const std::string& list, size_t depth, const std::u16string& title) {
  OutlineEntry row;
  row.kind = OutlineKind::kFolder;
  row.id = id;
  row.list = list;
  row.depth = depth;
  row.data.title = title;
  return row;
}
OutlineEntry Pin(const std::string& id, const std::string& list, size_t depth, const std::u16string& title) {
  OutlineEntry row;
  row.kind = OutlineKind::kPin;
  row.id = id;
  row.list = list;
  row.depth = depth;
  row.data.title = title;
  row.data.address = "https://example.test/" + id;
  return row;
}
OutlineEntry Pending(const std::string& id, const std::string& list, size_t depth) {
  OutlineEntry row;
  row.kind = OutlineKind::kPending;
  row.id = id;
  row.list = list;
  row.depth = depth;
  row.data.title = u"waiting";
  return row;
}

OutlineEntry Today(const std::string& id, const std::u16string& title) {
  OutlineEntry row;
  row.kind = OutlineKind::kToday;
  row.id = id;
  row.data.title = title;
  row.data.address = "https://example.test/" + id;
  return row;
}
OutlineEntry Divider(int count) {
  OutlineEntry row;
  row.kind = OutlineKind::kDivider;
  row.id = "today";
  row.data.count = count;
  return row;
}

// Work (folder) holds a pin and Docs (folder); Docs holds a pin; a loose pin; Misc (folder) holds a pin.
std::vector<OutlineEntry> Sample() {
  return {Folder("work", "", 0, u"Work"), Pin("p1", "work", 1, u"One"), Folder("docs", "work", 1, u"Docs"),
          Pin("p2", "docs", 2, u"Two"),   Pin("p3", "", 0, u"Three"),   Folder("misc", "", 0, u"Misc"),
          Pin("p4", "misc", 1, u"Four")};
}

void Keys() {
  const auto keys = crescent::OutlineKeys(Sample());
  Check(keys.size() == 7 && keys[0] == "f:work#0" && keys[1] == "p:p1#0" && keys[6] == "p:p4#0", "keys name kind and id");
  // Two pins of one address keep apart, and a folder and a pin of one id do not collide.
  const std::vector<OutlineEntry> twins = {Pin("a", "", 0, u"A"), Pin("a", "", 0, u"A again"), Folder("a", "", 0, u"A"), Pending("a", "", 0)};
  const auto twin_keys = crescent::OutlineKeys(twins);
  Check(twin_keys[0] == "p:a#0" && twin_keys[1] == "p:a#1" && twin_keys[2] == "f:a#0" && twin_keys[3] == "n:a#0", "duplicates are counted");
  // A rename or a move of the row's text does not change its key.
  auto renamed = Sample();
  renamed[0].data.title = u"Work, renamed";
  Check(crescent::OutlineKeys(renamed) == keys, "keys survive a rename");
  Check(crescent::OutlineKeys({}).empty(), "no rows, no keys");
}

void Flatten() {
  using crescent::FlattenOutline;
  const auto rows = Sample();
  using Shown = std::vector<size_t>;
  // Every folder starts shut: only the top level shows.
  Check((FlattenOutline(rows, {}) == Shown{0, 4, 5}), "all shut: the top level");
  // Work open: its pin and the folder Docs show (shut); Docs' pin does not.
  Check((FlattenOutline(rows, {"work"}) == Shown{0, 1, 2, 4, 5}), "work open");
  // Docs open under a shut Work: nothing of it shows.
  Check((FlattenOutline(rows, {"docs"}) == Shown{0, 4, 5}), "docs open under a shut work");
  Check((FlattenOutline(rows, {"work", "docs", "misc"}) == Shown{0, 1, 2, 3, 4, 5, 6}), "all open");
  Check(FlattenOutline({}, {"work"}).empty(), "no rows");
  // A row whose folder is not listed (stale data): hidden until that folder is open.
  Check(FlattenOutline({Pin("x", "gone", 1, u"X")}, {}).empty(), "a stale folder hides its row");
  Check((FlattenOutline({Pin("x", "gone", 1, u"X")}, {"gone"}) == Shown{0}), "and shows it once it is open");
  // A loop in malformed data ends: nothing shows.
  Check(FlattenOutline({Folder("a", "b", 1, u"A"), Folder("b", "a", 1, u"B"), Pin("c", "a", 2, u"C")}, {}).empty(), "a loop ends");
}

size_t Count(const crescent::OutlineDiff& diff, OutlineOpType type) { return diff.count(type); }

void Diff() {
  using crescent::DiffOutline;
  const auto base = Sample();
  // Nothing changed: no ops at all.
  Check(DiffOutline(base, base).empty(), "equal outlines have no ops");
  Check(DiffOutline({}, {}).empty(), "two empty outlines");

  // A title, a page coming to the front, its icon arriving: updates only, in place.
  auto changed = base;
  changed[1].data.title = u"One, later";
  changed[3].data.active = true;
  changed[3].data.has_icon = true;
  auto diff = DiffOutline(base, changed);
  Check(diff.ops.size() == 2 && Count(diff, OutlineOpType::kUpdate) == 2 && !diff.structural(), "state changes are updates and nothing else");
  Check(diff.ops[0].key == "p:p1#0" && diff.ops[0].from == 1 && diff.ops[0].to == 1, "an update names the row and its place");
  // A folder renamed: one update.
  changed = base;
  changed[5].data.title = u"Misc, renamed";
  diff = DiffOutline(base, changed);
  Check(diff.ops.size() == 1 && diff.ops[0].type == OutlineOpType::kUpdate && diff.ops[0].key == "f:misc#0", "a rename is one update");

  // A pin added at the end of a folder, one removed.
  changed = base;
  changed.insert(changed.begin() + 4, Pin("p9", "docs", 2, u"Nine"));
  diff = DiffOutline(base, changed);
  Check(diff.ops.size() == 1 && diff.ops[0].type == OutlineOpType::kInsert && diff.ops[0].to == 4 && diff.ops[0].key == "p:p9#0", "an insert");
  Check(diff.structural(), "an insert is structural");
  changed = base;
  changed.erase(changed.begin() + 1);
  diff = DiffOutline(base, changed);
  Check(diff.ops.size() == 1 && diff.ops[0].type == OutlineOpType::kRemove && diff.ops[0].from == 1 && diff.ops[0].key == "p:p1#0", "a remove");
  // A shut folder's rows are not in the list at all: the diff is of the whole outline, so a folder holding rows going away is several removes.
  changed = base;
  changed.erase(changed.begin() + 5, changed.end());
  diff = DiffOutline(base, changed);
  Check(diff.ops.size() == 2 && Count(diff, OutlineOpType::kRemove) == 2 && diff.ops[0].from == 5 && diff.ops[1].from == 6, "a folder and its pin removed");

  // A loose pin dragged to the top: one move (the others keep their order).
  changed = base;
  std::rotate(changed.begin(), changed.begin() + 4, changed.begin() + 5);  // p3 first
  changed[0].depth = 0;
  diff = DiffOutline(base, changed);
  Check(diff.ops.size() == 1 && diff.ops[0].type == OutlineOpType::kMove && diff.ops[0].key == "p:p3#0" && diff.ops[0].from == 4 && diff.ops[0].to == 0,
        "dragging a pin to the top is one move");
  // The first row to the end: also one move, of that row.
  changed = base;
  std::rotate(changed.begin(), changed.begin() + 1, changed.end());
  diff = DiffOutline(base, changed);
  Check(Count(diff, OutlineOpType::kMove) == 1 && diff.ops.size() == 1 && diff.ops[0].key == "f:work#0", "a row moved to the end is one move");

  // A pin into a folder it sat right before: the order of the rows is the same, only its folder differs: still a move.
  const std::vector<OutlineEntry> before = {Folder("f", "", 0, u"F"), Pin("a", "", 0, u"A")};
  const std::vector<OutlineEntry> after = {Folder("f", "", 0, u"F"), Pin("a", "f", 1, u"A")};
  diff = DiffOutline(before, after);
  Check(diff.ops.size() == 1 && diff.ops[0].type == OutlineOpType::kMove && diff.ops[0].key == "p:a#0", "into a folder is a move though the order is the same");

  // Moved and renamed: a move and an update, in that order.
  changed = base;
  std::rotate(changed.begin(), changed.begin() + 4, changed.begin() + 5);
  changed[0].data.title = u"Three, renamed";
  diff = DiffOutline(base, changed);
  Check(diff.ops.size() == 2 && diff.ops[0].type == OutlineOpType::kMove && diff.ops[1].type == OutlineOpType::kUpdate, "moves come before updates");

  // The order of the ops: removes, inserts, moves, updates.
  changed = base;
  changed.erase(changed.begin() + 6);                       // p4 gone
  changed.insert(changed.begin() + 2, Pin("n1", "work", 1, u"New"));  // one in
  std::rotate(changed.begin(), changed.begin() + 5, changed.begin() + 6);  // p3 first
  changed[0].depth = 0;
  changed[1].data.title = u"Work, renamed";                 // (now the second row: a rename)
  diff = DiffOutline(base, changed);
  Check(diff.ops.size() >= 3, "several kinds at once");
  bool ordered = true;
  for (size_t i = 1; i < diff.ops.size(); ++i) ordered = ordered && static_cast<int>(diff.ops[i - 1].type) <= static_cast<int>(diff.ops[i].type);
  Check(ordered, "removes, inserts, moves, updates");

  // The same pin twice, one gone: the later one (the key "#1") is what goes.
  const std::vector<OutlineEntry> twins = {Pin("a", "", 0, u"A"), Pin("a", "", 0, u"A")};
  diff = DiffOutline(twins, {twins[0]});
  Check(diff.ops.size() == 1 && diff.ops[0].type == OutlineOpType::kRemove && diff.ops[0].key == "p:a#1", "twins are counted in order");

  // A whole Space swapped: everything out, everything in, nothing moved.
  diff = DiffOutline(base, {Pin("z1", "", 0, u"Z"), Pin("z2", "", 0, u"Z2")});
  Check(Count(diff, OutlineOpType::kRemove) == 7 && Count(diff, OutlineOpType::kInsert) == 2 && Count(diff, OutlineOpType::kMove) == 0, "a different Space");
  // From nothing: all inserts. To nothing: all removes.
  Check(Count(DiffOutline({}, base), OutlineOpType::kInsert) == 7 && DiffOutline({}, base).ops.size() == 7, "from empty");
  Check(Count(DiffOutline(base, {}), OutlineOpType::kRemove) == 7 && DiffOutline(base, {}).ops.size() == 7, "to empty");

  // A long list with a few changes stays proportionate (and fast: the longest-run search is n log n).
  std::vector<OutlineEntry> big;
  for (int i = 0; i < 5000; ++i) big.push_back(Pin("pin" + std::to_string(i), "", 0, u"Pin"));
  auto big_changed = big;
  big_changed[10].data.title = u"renamed";
  big_changed.erase(big_changed.begin() + 2000);
  std::rotate(big_changed.begin() + 100, big_changed.begin() + 4000, big_changed.begin() + 4001);
  diff = DiffOutline(big, big_changed);
  Check(Count(diff, OutlineOpType::kRemove) == 1 && Count(diff, OutlineOpType::kMove) == 1 && Count(diff, OutlineOpType::kUpdate) == 1 && diff.ops.size() == 3,
        "5000 rows: a remove, a move and an update");
}

void Geometry() {
  using namespace crescent;
  // 100 rows of 28 with a gap of 2: a row every 30; no gap after the last.
  const RowGeometry g = UniformRowGeometry(100, 28, 2);
  Check(g.size() == 100 && g.tops[0] == 0 && g.tops[1] == 30 && g.tops[99] == 2970 && g.total == 2998, "uniform geometry");
  Check(RowIndexAt(g, 0) == 0 && RowIndexAt(g, 27) == 0, "inside the first row");
  Check(RowIndexAt(g, 28) == 1 && RowIndexAt(g, 29) == 1, "the gap belongs to the row after");
  Check(RowIndexAt(g, 30) == 1 && RowIndexAt(g, 57) == 1 && RowIndexAt(g, 58) == 2, "boundaries");
  Check(RowIndexAt(g, 2997) == 99 && RowIndexAt(g, 2998) == 100 && RowIndexAt(g, 99999) == 100, "past the last row");
  Check(RowIndexAt(RowGeometry{}, 0) == 0, "no rows");

  // Mixed heights (a row with a second line).
  const RowGeometry mixed = BuildRowGeometry({28, 44, 28, 10}, 4);
  Check(mixed.tops == (std::vector<int>{0, 32, 80, 112}) && mixed.total == 122, "mixed heights");
  Check(RowIndexAt(mixed, 31) == 1 && RowIndexAt(mixed, 75) == 1 && RowIndexAt(mixed, 77) == 2, "mixed boundaries");

  // The built band: what shows plus a screen above and below.
  const RowRange shown = RowsInBand(g, 600, 300, 0);
  Check(shown.first == 20 && shown.last == 30, "the rows the viewport touches");  // 600..900: rows 20..29
  const RowRange wide = RowsInBand(g, 600, 300, 300);
  Check(wide.first == 10 && wide.last == 40, "one screen more each way");
  Check(RowsInBand(g, 0, 300, 300).first == 0, "no rows before the first");
  Check(RowsInBand(g, 2900, 300, 300).last == 100, "none after the last");
  Check(RowsInBand(g, 99999, 300, 0).size() == 0, "scrolled past the end builds nothing");
  Check((RowsInBand(g, 0, 0, 0) == RowRange{0, 24}), "no viewport yet: the first rows");
  Check((RowsInBand(UniformRowGeometry(5, 28, 2), 0, 0, 0) == RowRange{0, 5}), "fewer rows than that");
  Check(RowsInBand(RowGeometry{}, 0, 300, 300).size() == 0, "an empty list builds nothing");
  // A tall viewport over a long list builds rows in proportion to what shows, not to the list.
  const RowGeometry huge = UniformRowGeometry(20000, 28, 2);
  Check(RowsInBand(huge, 300000, 600, 600).size() <= 65, "20000 rows build about 60");

  // Held rows stay built wherever they are; the result is sorted and has each once.
  const auto built = RowsToRealize({20, 25}, {3, 22, 90, 500}, 100);
  Check((built == std::vector<size_t>{3, 20, 21, 22, 23, 24, 90}), "the band and the held rows, a row past the end dropped");
  Check(RowsToRealize({}, {}, 100).empty(), "nothing held, no band");
  Check((RowsToRealize({0, 5}, {}, 3) == std::vector<size_t>{0, 1, 2}), "a band is cut at the count");

  // The scroll stays with the first row in view when rows come in above it.
  std::vector<std::string> old_keys;
  for (int i = 0; i < 100; ++i) old_keys.push_back("k" + std::to_string(i));
  std::vector<std::string> new_keys = old_keys;
  new_keys.insert(new_keys.begin(), {"n1", "n2", "n3"});
  const RowGeometry bigger = UniformRowGeometry(103, 28, 2);
  // Scrolled to 605: row 20 (top 600) is in view with 5 points above it hidden. Three rows above it: it is at 690 now; keep that offset.
  Check(AnchoredScrollTop(old_keys, g, new_keys, bigger, 605, 300) == 695, "rows inserted above: the view moves down with its row");
  // Rows inserted below do not move the view.
  std::vector<std::string> below = old_keys;
  below.push_back("late");
  Check(AnchoredScrollTop(old_keys, g, below, UniformRowGeometry(101, 28, 2), 605, 300) == 605, "rows inserted below");
  // The first row in view is removed: the next one stands in for it.
  std::vector<std::string> removed = old_keys;
  removed.erase(removed.begin() + 20);
  // (row 21 was at 630, 25 below the view's top at 605; now it is row 20, at 600: 600 - 25 = 575)
  Check(AnchoredScrollTop(old_keys, g, removed, UniformRowGeometry(99, 28, 2), 605, 300) == 575, "a removed row is stood in for by the next");
  // Nothing in common: the offset is kept, within the new height.
  // The first row in view is dropped five places down: the view stays with the rows around it, it does not follow the row.
  std::vector<std::string> dropped = old_keys;
  dropped.erase(dropped.begin() + 20);
  dropped.insert(dropped.begin() + 25, "k20");
  Check(AnchoredScrollTop(old_keys, g, dropped, g, 605, 300, {"k20"}) == 575, "a moved row is not the anchor");
  Check(AnchoredScrollTop(old_keys, g, dropped, g, 605, 300) == 755, "(it would have followed the row)");
  Check(AnchoredScrollTop(old_keys, g, {"x"}, UniformRowGeometry(1, 28, 2), 605, 300) == 0, "another list: back at the top");
  Check(AnchoredScrollTop({}, RowGeometry{}, new_keys, bigger, 40, 300) == 40, "from an empty list the offset stays");
  Check(ClampScrollTop(5000, 2998, 300) == 2698 && ClampScrollTop(-4, 2998, 300) == 0 && ClampScrollTop(10, 100, 300) == 0, "clamped to the list");

  // Right to left: a row's left edge mirrors across the list.
  Check(MirrorRowX(12, 200, 260, false) == 12 && MirrorRowX(12, 200, 260, true) == 48, "RTL mirroring");
}

void Refresh() {
  using namespace crescent;
  // What each change asks of an outline.
  Check(DirtyKindOf(OutlineEvent::kTabTitle) == DirtyKind::kRowState, "a title is a row's state");
  Check(DirtyKindOf(OutlineEvent::kTabIcon) == DirtyKind::kRowState, "an icon is a row's state");
  Check(DirtyKindOf(OutlineEvent::kTabLoading) == DirtyKind::kRowState, "loading is a row's state");
  Check(DirtyKindOf(OutlineEvent::kSelection) == DirtyKind::kRowState, "the page in front is a row's state");
  Check(DirtyKindOf(OutlineEvent::kSnoozeTick) == DirtyKind::kRowState, "the snooze tick is a row's state");
  Check(DirtyKindOf(OutlineEvent::kFolderPreviews) == DirtyKind::kRowState, "previews are a row's state");
  for (const auto event : {OutlineEvent::kTabInserted, OutlineEvent::kTabRemoved, OutlineEvent::kTabMoved, OutlineEvent::kTabPinnedChanged,
                           OutlineEvent::kTabSpaceChanged, OutlineEvent::kTabFolderChanged, OutlineEvent::kFoldersPref, OutlineEvent::kRegistryPref,
                           OutlineEvent::kImportedPref})
    Check(DirtyKindOf(event) == DirtyKind::kStructure, "membership and order are structure");
  Check(DirtyKindOf(OutlineEvent::kSpaceShown) == DirtyKind::kSpaceShown, "another Space shown");
  // Merging: structure absorbs state; the Space shown absorbs both; none changes nothing.
  Check(MergeDirty(DirtyKind::kRowState, DirtyKind::kStructure) == DirtyKind::kStructure, "structure absorbs state");
  Check(MergeDirty(DirtyKind::kStructure, DirtyKind::kRowState) == DirtyKind::kStructure, "in either order");
  Check(MergeDirty(DirtyKind::kStructure, DirtyKind::kSpaceShown) == DirtyKind::kSpaceShown, "a Space switch absorbs structure");
  Check(MergeDirty(DirtyKind::kSpaceShown, DirtyKind::kRowState) == DirtyKind::kSpaceShown, "and state");
  Check(MergeDirty(DirtyKind::kNone, DirtyKind::kRowState) == DirtyKind::kRowState && MergeDirty(DirtyKind::kNone, DirtyKind::kNone) == DirtyKind::kNone, "none");
  // Only structure builds rows again.
  Check(!DirtyBuildsRows(DirtyKind::kNone) && !DirtyBuildsRows(DirtyKind::kRowState), "no walk for state");
  Check(DirtyBuildsRows(DirtyKind::kStructure) && DirtyBuildsRows(DirtyKind::kSpaceShown), "a walk for structure");
}
}  // namespace

OutlineEntry SnoozeHeader(int count) {
  OutlineEntry row;
  row.kind = OutlineKind::kSnoozeHeader;
  row.id = "snoozed:section";
  row.data.count = count;
  return row;
}
OutlineEntry Snoozed(const std::string& id, const std::u16string& title, const std::u16string& chip) {
  OutlineEntry row;
  row.kind = OutlineKind::kSnoozed;
  row.id = id;
  row.list = "snoozed:section";  // as a pin is in a folder: the fold hides it
  row.data.title = title;
  row.data.chip = chip;
  row.data.address = "https://example.test/" + id;
  return row;
}

// A card's Snoozed section (the header, then the sleeping pins): keys of their own, the header folds the rows like a folder, a pin that woke is a remove and one that was snoozed an insert, a time left
// that counted down only a repaint of its row, and a new count on the header only a repaint of it.
void SnoozedRows() {
  std::vector<OutlineEntry> rows = Sample();
  const size_t pinned = rows.size();
  rows.push_back(SnoozeHeader(2));
  rows.push_back(Snoozed("a", u"Alpha", u"2h"));
  rows.push_back(Snoozed("b", u"Beta", u"15h"));
  rows.push_back(Divider(1));
  rows.push_back(Today("h1", u"One"));
  const auto keys = crescent::OutlineKeys(rows);
  Check(keys[pinned] == "z:snoozed:section#0" && keys[pinned + 1] == "s:a#0" && keys[pinned + 2] == "s:b#0", "the header's key and a snoozed row's");
  // Open (the section starts open): the header, its rows, the divider and Today all show.
  const auto open = crescent::FlattenOutline(rows, {"snoozed:section"});
  Check(std::find(open.begin(), open.end(), pinned + 1) != open.end() && std::find(open.begin(), open.end(), pinned + 2) != open.end(), "an open section shows its rows");
  // Folded: the header stays, its rows go, and what follows (the divider, Today) stays.
  const auto folded = crescent::FlattenOutline(rows, {});
  Check(std::find(folded.begin(), folded.end(), pinned) != folded.end(), "a folded section keeps its header");
  Check(std::find(folded.begin(), folded.end(), pinned + 1) == folded.end() && std::find(folded.begin(), folded.end(), pinned + 2) == folded.end(), "a folded section hides its rows");
  Check(std::find(folded.begin(), folded.end(), pinned + 3) != folded.end() && std::find(folded.begin(), folded.end(), pinned + 4) != folded.end(), "the divider and Today show whichever way it is");
  // A pin woke: one remove, the other keeps its place, the count is one repaint.
  std::vector<OutlineEntry> woke = rows;
  woke.erase(woke.begin() + static_cast<std::ptrdiff_t>(pinned) + 1);
  woke[pinned].data.count = 1;
  const auto woken = crescent::DiffOutline(rows, woke);
  Check(woken.count(OutlineOpType::kRemove) == 1 && woken.count(OutlineOpType::kMove) == 0 && woken.count(OutlineOpType::kInsert) == 0 && woken.count(OutlineOpType::kUpdate) == 1, "a pin that woke");
  // A pin was snoozed: an insert (at its place by wake time) and the count.
  std::vector<OutlineEntry> more = rows;
  more.insert(more.begin() + static_cast<std::ptrdiff_t>(pinned) + 2, Snoozed("c", u"Gamma", u"5h"));
  more[pinned].data.count = 3;
  const auto added = crescent::DiffOutline(rows, more);
  Check(added.count(OutlineOpType::kInsert) == 1 && added.count(OutlineOpType::kMove) == 0 && added.count(OutlineOpType::kRemove) == 0, "a pin that was snoozed");
  // The time left counted down: a repaint of that row, nothing moved.
  std::vector<OutlineEntry> later = rows;
  later[pinned + 1].data.chip = u"1h";
  const auto counted = crescent::DiffOutline(rows, later);
  Check(counted.count(OutlineOpType::kUpdate) == 1 && !counted.structural(), "the time left is a repaint");
  // A pin of one identity that is a snoozed row and a pin of the card's pinned rows: two rows with keys of their own.
  std::vector<OutlineEntry> both = {Pin("x", "", 0, u"Pin"), Snoozed("x", u"Sleeping", u"1h")};
  const auto both_keys = crescent::OutlineKeys(both);
  Check(both_keys[0] != both_keys[1], "a pin's key and a snoozed row's differ");
}

// A card's Today (the divider, then the Space's unpinned tabs under it): keys of their own, always shown, a tab that came is an insert and one that went a remove, a reordered tab a move, and a new count
// on the divider only a repaint of it.
void TodayRows() {
  std::vector<OutlineEntry> rows = Sample();
  const size_t pinned = rows.size();
  rows.push_back(Divider(2));
  rows.push_back(Today("h1", u"One"));
  rows.push_back(Today("h2", u"Two"));
  const auto keys = crescent::OutlineKeys(rows);
  Check(keys[pinned] == "d:today#0", "the divider's key");
  Check(keys[pinned + 1] == "t:h1#0" && keys[pinned + 2] == "t:h2#0", "a Today tab's key is its handle's");
  // Today's rows are at the top level: they show whichever folders are open.
  const auto shown = crescent::FlattenOutline(rows, {});
  Check(std::find(shown.begin(), shown.end(), pinned) != shown.end() && std::find(shown.begin(), shown.end(), pinned + 2) != shown.end(), "the divider and Today show with every folder shut");
  // A tab came at the end: one insert; the divider's count changed with it: one update.
  std::vector<OutlineEntry> more = rows;
  more.push_back(Today("h3", u"Three"));
  more[pinned].data.count = 3;
  const auto grown = crescent::DiffOutline(rows, more);
  Check(grown.count(OutlineOpType::kInsert) == 1 && grown.count(OutlineOpType::kUpdate) == 1 && grown.count(OutlineOpType::kMove) == 0 && grown.count(OutlineOpType::kRemove) == 0, "a tab that came");
  // The first tab closed: one remove, the other keeps its place.
  std::vector<OutlineEntry> fewer = rows;
  fewer.erase(fewer.begin() + static_cast<std::ptrdiff_t>(pinned) + 1);
  fewer[pinned].data.count = 1;
  const auto shrunk = crescent::DiffOutline(rows, fewer);
  Check(shrunk.count(OutlineOpType::kRemove) == 1 && shrunk.count(OutlineOpType::kMove) == 0 && shrunk.count(OutlineOpType::kInsert) == 0, "a tab that went");
  // Two tabs swapped: one of them moves.
  std::vector<OutlineEntry> swapped = rows;
  std::swap(swapped[pinned + 1], swapped[pinned + 2]);
  const auto moved = crescent::DiffOutline(rows, swapped);
  Check(moved.count(OutlineOpType::kMove) == 1 && moved.count(OutlineOpType::kInsert) == 0 && moved.count(OutlineOpType::kRemove) == 0, "a tab that moved");
  // A title that changed repaints its row only (and nothing is walked again).
  std::vector<OutlineEntry> retitled = rows;
  retitled[pinned + 1].data.title = u"Uno";
  const auto repainted = crescent::DiffOutline(rows, retitled);
  Check(repainted.count(OutlineOpType::kUpdate) == 1 && !repainted.structural(), "a title is a repaint");
  // A pin and a Today tab of one address are two rows with their own keys.
  std::vector<OutlineEntry> both = {Pin("x", "", 0, u"Pin"), Today("x", u"Tab")};
  const auto both_keys = crescent::OutlineKeys(both);
  Check(both_keys[0] != both_keys[1], "a pin's key and a Today tab's differ");
}

// A shut folder keeps the tab in use in view, and the folders on the way to it.
void KeptUnderShutFolders() {
  using Shown = std::vector<size_t>;
  std::vector<OutlineEntry> rows = {Folder("work", "", 0, u"Work"), Pin("a", "work", 1, u"A"), Folder("docs", "work", 1, u"Docs"), Pin("b", "docs", 2, u"B"), Pin("c", "docs", 2, u"C"), Pin("d", "", 0, u"D")};
  rows[2].kept = rows[3].kept = true;
  Check((crescent::FlattenOutline(rows, {}) == Shown{0, 2, 3, 5}), "the kept pin and its folder show under the shut one, nothing else of it");
  Check((crescent::FlattenOutline(rows, {"work"}) == Shown{0, 1, 2, 3, 5}), "the inner folder shut keeps its own");
  Check((crescent::FlattenOutline(rows, {"docs"}) == Shown{0, 2, 3, 5}), "an open folder in a shut one shows what is kept, not all it holds");
  rows[2].kept = false;
  Check((crescent::FlattenOutline(rows, {}) == Shown{0, 5}), "a row whose folder does not show does not either");
  std::vector<OutlineEntry> before = rows;
  rows[1].kept = true;
  Check(crescent::DiffOutline(before, rows).structural(), "a row that is kept now changes which rows show");
}

// The places of a row's parts are the sidebar's (folder_views.cc reads the same numbers).
void RowShapes() {
  using crescent::SidebarRowShapeFor;
  Check(SidebarRowShapeFor(false, 0).loose && SidebarRowShapeFor(false, 0).start == 0 && SidebarRowShapeFor(false, 0).icon == 8, "a loose pin: the whole row");
  Check(SidebarRowShapeFor(true, 0).start == 0 && SidebarRowShapeFor(true, 0).icon == 8 && crescent::FolderRowOverhangs(true, 0) && !crescent::FolderRowOverhangs(true, 1) && !crescent::FolderRowOverhangs(false, 0), "a folder's icon is under the pins' icons");
  Check(SidebarRowShapeFor(false, 1).start == 20 && SidebarRowShapeFor(false, 1).icon == 32, "a pin in a folder");
  Check(SidebarRowShapeFor(true, 1).icon == 20 && SidebarRowShapeFor(false, 2).icon == 44, "a folder in a folder, and its pin");
  Check(SidebarRowShapeFor(false, 20).icon == SidebarRowShapeFor(false, 8).icon, "no deeper than eight levels");
}

// Several rows dragged together land as one block, in their order, whichever way they went.
void Blocks() {
  using List = std::vector<std::string>;
  using crescent::BlockPlace;
  using crescent::PlaceForBlock;
  // The tiles of the grid: the slot counts the ones that stay.
  const List grid = {"a", "b", "c", "d"};
  Check((crescent::WithBlockAt(grid, List{"a", "b"}, 2) == List{"c", "d", "a", "b"}), "two Favorites to the end");
  Check((crescent::WithBlockAt(grid, List{"c", "d"}, 0) == List{"c", "d", "a", "b"}), "two Favorites to the start");
  Check((crescent::WithBlockAt(grid, List{"a", "c"}, 1) == List{"b", "a", "c", "d"}), "two that were apart, together in the middle");
  Check((crescent::WithBlockAt(grid, List{"b", "x"}, 3) == List{"a", "c", "d", "b", "x"}), "a Favorite and a pin");
  Check((crescent::WithBlockAt(grid, List{"x"}, 9) == List{"a", "b", "c", "d", "x"}), "no further than the end");
  // The pins of a list: the pointer names a row, which may be one of them.
  const List pins = {"p1", "p2", "p3", "p4"};
  Check(PlaceForBlock(pins, {"p1", "p3", "p4"}, "p3", false) == BlockPlace{"", false}, "after p2, when all after it are dragged: the end");
  Check(PlaceForBlock(pins, {"p1", "p3"}, "p3", false) == BlockPlace{"p4", false}, "after p2: before the next row that stays");
  Check(PlaceForBlock(pins, {"p3", "p4"}, "p1", false) == BlockPlace{"p1", false}, "upward");
  Check(PlaceForBlock(pins, {"p1", "p2"}, "", false) == BlockPlace{"", false}, "to the end");
  // Dropped back where they were: nothing.
  const List back = {"p", "a", "b", "c"};
  Check(!PlaceForBlock(back, {"a", "b"}, "a", false), "below the row above them");
  Check(!PlaceForBlock(back, {"a", "b"}, "b", false), "between them");
  Check(!PlaceForBlock(back, {"a", "b"}, "c", false), "above the row below them");
  Check(!PlaceForBlock(back, {"c"}, "", false) && !PlaceForBlock(back, {"p"}, "", true) && !PlaceForBlock(back, {"p"}, "a", false), "one row in its own place");
  Check(!PlaceForBlock(back, {"p", "a", "b", "c"}, "b", false), "all of them");
  // Two with a row between them: the drop there brings them together.
  Check(PlaceForBlock(back, {"a", "c"}, "c", false) == BlockPlace{"", false} && PlaceForBlock(back, {"a", "c"}, "b", false) == BlockPlace{"b", false}, "apart, dropped beside one of them");
  // From another list the place is as the pointer named it.
  using crescent::SlotOfGap;
  Check(SlotOfGap({"a", "b"}, "a", "b") == 1 && SlotOfGap({"x", "a", "b"}, "a", "b") == 2, "one more before the gap: it is still between the two");
  Check(SlotOfGap({"b", "c"}, "a", "b") == 0 && SlotOfGap({"c", "a"}, "a", "b") == 2, "one of the two is gone: beside the other");
  Check(SlotOfGap({"c", "d"}, "a", "b") == 2 && SlotOfGap({}, "a", "b") == 0 && SlotOfGap({"a", "b"}, "b", "") == 2 && SlotOfGap({"a"}, "", "a") == 0 && SlotOfGap({"a"}, "", "") == 1, "both are gone: the end; and the ends");
  Check(PlaceForBlock(back, {"x", "y"}, "b", false) == BlockPlace{"b", false} && PlaceForBlock(back, {"x"}, "", true) == BlockPlace{"", true} && PlaceForBlock({}, {"x"}, "", false) == BlockPlace{}, "rows of another list");
}

int main() {
  Keys();
  Blocks();
  SnoozedRows();
  TodayRows();
  Flatten();
  KeptUnderShutFolders();
  RowShapes();
  Diff();
  Geometry();
  Refresh();
  if (failures) {
    std::fprintf(stderr, "%d check(s) failed\n", failures);
    return 1;
  }
  std::puts("SIDEBAR_OUTLINE_PASS");
  return 0;
}
