// Copyright 2026 Crescent Authors. MIT License.
// The pure rules of deleting a Profile (crescent/profile_delete_policy.h): the typed name, the sentence that counts what goes, the choice for Spaces, what a failing send before the delete
// does, and the host's list of deleted Profiles with what a start does with it. Synthetic values.
#include <stdio.h>

#include <algorithm>
#include <array>
#include <functional>
#include <initializer_list>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "base/at_exit.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/i18n/icu_util.h"
#include "base/json/json_reader.h"
#include "base/strings/escape.h"
#include "base/strings/utf_string_conversions.h"
#include "crescent/kept_pins.h"
#include "crescent/pin_state.h"
#include "crescent/profile_delete_policy.h"
#include "crescent/snapshot_policy.h"
#include "crescent/space_operations.h"
#include "crescent/workspace_registry.h"
#include "crescent/window_pins.h"
#include "url/gurl.h"

namespace {

int g_checks = 0;
int g_failures = 0;

void Check(bool ok, const char* what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    fprintf(stderr, "FAIL %s\n", std::string(what).c_str());
  }
}

using namespace crescent;

constexpr char kA[] = "11111111-1111-4111-8111-111111111111";
constexpr char kB[] = "22222222-2222-4222-8222-222222222222";

bool Has(const std::u16string& text, const std::u16string& part) {
  return text.find(part) != std::u16string::npos;
}

void TypedName() {
  Check(ProfileDisplayName(u"") == u"Profile" && ProfileDisplayName(u"Work") == u"Work" && ProfileDisplayName(u" ") == u" ", "a Profile with no name shows as Profile; a blank one is shown as it is");
  Check(TypedNameMatches(u"Work", u"Work"), "the exact name matches");
  Check(!TypedNameMatches(u"work", u"Work") && !TypedNameMatches(u"WORK", u"Work"), "case matters");
  Check(!TypedNameMatches(u"Work ", u"Work") && !TypedNameMatches(u" Work", u"Work") && !TypedNameMatches(u"Wor k", u"Work"), "nothing is trimmed: a trailing or a leading space does not match");
  Check(!TypedNameMatches(u"", u"Work") && !TypedNameMatches(u"Wor", u"Work") && !TypedNameMatches(u"Work2", u"Work"), "nothing, a part, or more does not match");
  Check(TypedNameMatches(u"Café", u"Café") && TypedNameMatches(u"Café", u"Café"), "a letter typed as two code points is the letter of one (NFC)");
  Check(!TypedNameMatches(u"Cafe", u"Café"), "but a letter without its accent is another letter");
  Check(TypedNameMatches(u"Work \U0001F680", u"Work \U0001F680") && !TypedNameMatches(u"Work", u"Work \U0001F680"), "an emoji is part of the name");
  Check(TypedNameMatches(u"Profile", ProfileDisplayName(u"")) && !TypedNameMatches(u"", ProfileDisplayName(u"")), "a Profile with no name is confirmed by typing Profile");
}

void Counts() {
  ProfileCounts c;
  c.spaces = 3;
  c.pins = 12;
  c.open_tabs = 5;
  c.passwords = 2;
  c.extensions = 4;
  const std::u16string many = ConfirmationText(c);
  Check(Has(many, u"3 Spaces, 12 pins, 5 open tabs, 2 saved passwords, 4 extensions") && Has(many, u"from this computer") && Has(many, u"Nothing can bring it back."), "the sentence counts what goes");
  c = {};
  c.spaces = c.extensions = 1;
  c.pins = c.open_tabs = c.passwords = 1;
  const std::u16string one = ConfirmationText(c);
  Check(Has(one, u"1 Space, 1 pin, 1 open tab, 1 saved password, 1 extension.") && !Has(one, u"Spaces"), "one of each is singular");
  c = {};
  c.pins = c.open_tabs = c.passwords = 0;
  Check(Has(ConfirmationText(c), u"0 Spaces, 0 pins, 0 open tabs, 0 saved passwords, 0 extensions"), "none is plural");
  Check(!Has(many, u"Mac") && !Has(one, u"Mac"), "the computer, never the Mac");
  c = {};
  c.spaces = 1;
  c.pins = c.open_tabs = 1;
  c.extensions = 1;
  c.passwords = std::nullopt;
  Check(Has(ConfirmationText(c), u"1 open tab, its saved passwords, 1 extension"), "passwords the store has not counted are named without a number");
  // A Profile with no window: its kept pins are counted as kept, its open tabs are not shown (not as 0), and the sentence says why.
  c = {};
  c.spaces = 2;
  c.windows_open = false;
  c.pins = 3;
  c.open_tabs = 0;
  c.passwords = 0;
  const std::u16string closed = ConfirmationText(c);
  Check(Has(closed, u"2 Spaces, 3 pins kept, 0 saved passwords, 0 extensions"), "with no window open the pins are the kept ones");
  Check(Has(closed, u"It has no window open, so its open tabs are not counted.") && !Has(closed, u"0 open tabs"), "open tabs are not shown as 0, and the sentence says why");
  c.pins = std::nullopt;
  const std::u16string unknown = ConfirmationText(c);
  Check(!Has(unknown, u"pins kept") && !Has(unknown, u"0 pins") && Has(unknown, u"its pins and open tabs are not counted"), "pins that are not known are left out, not shown as 0");
  Check(!CanDeleteProfile(0) && !CanDeleteProfile(1) && CanDeleteProfile(2), "the last Profile is never deleted");
  Check(Has(LastProfileNote(), u"only Profile") && !Has(LastProfileNote(), u"Mac"), "and the note says so");
}

void Spaces() {
  Check(!OffersSpaceChoice(0, false) && !OffersSpaceChoice(1, false), "no choice for an empty Home alone");
  Check(OffersSpaceChoice(1, true) && OffersSpaceChoice(2, false) && OffersSpaceChoice(5, true), "a choice when there is more than an empty Home");
  const std::vector<std::u16string> labels = SpaceChoiceLabels({u"Work", u""});
  Check(labels.size() == 3 && labels[0] == u"Move to “Work”" && labels[1] == u"Move to “Profile”" && labels[2] == u"Delete them with the Profile", "the choices: move to each other Profile, then delete");
  Check(SpacesQuestion(1) == u"What happens to its 1 Space?" && SpacesQuestion(2) == u"What happens to its 2 Spaces?" && SpacesQuestion(0) == u"What happens to its 0 Spaces?", "the question is singular for one Space");
  Check(SpaceChoiceLabels({}).size() == 1, "with no other Profile only deleting is left");
  Check(DecodeSpaceChoice(0, 2).move && DecodeSpaceChoice(1, 2).move && DecodeSpaceChoice(1, 2).profile == 1 && !DecodeSpaceChoice(2, 2).move && !DecodeSpaceChoice(0, 0).move, "an index is a move to a Profile or the delete");
}

void BeforeTheDelete() {
  Check(AfterSendBeforeDelete(false, "SYNC_FAILED:X", 3) == BeforeDelete::kGoOn, "with phone sync off there is nothing to send");
  Check(AfterSendBeforeDelete(true, "", 1) == BeforeDelete::kGoOn, "a send that went through goes on");
  Check(AfterSendBeforeDelete(true, "RECORD_UNREADABLE", 1) == BeforeDelete::kGoOn, "a record that cannot be read cannot be sent over: the delete replaces it and goes on");
  Check(AfterSendBeforeDelete(true, "HUB_UNREADABLE_TREE", 1) == BeforeDelete::kTryAgain && AfterSendBeforeDelete(true, "COMMAND_REFUSED:X", 2) == BeforeDelete::kTryAgain, "a failure is tried again");
  Check(AfterSendBeforeDelete(true, "SYNC_FAILED:INCOMPLETE", kSendTries) == BeforeDelete::kGoOnBehind && AfterSendBeforeDelete(true, "COMMAND_REFUSED:STATE_FULL", kSendTries + 1) == BeforeDelete::kGoOnBehind &&
        AfterSendBeforeDelete(true, "NOT_RUNNING", kSendTries) == BeforeDelete::kGoOnBehind,
        "after the tries the delete goes on, and the person is told phone sync is behind");
  const std::u16string note = BehindNote();
  Check(Has(BehindTitle(), u"behind") && Has(note, u"computer") && !Has(note, u"Mac"), "the note says phone sync is behind, and says computer");
  Check(Has(note, u"moved to another Profile in the last few minutes") && Has(note, u"30 days") && Has(note, u"the next good send does"), "the note names the first thing at stake: a Space moved a moment ago and not sent, lost at the purge unless a send comes first");
  Check(Has(note, u"phone sync still shows") && Has(note, u"delete it again after phone sync has sent successfully") && Has(note, u"Nothing else is at risk"), "and the second: a page still shown that was dropped keeps the Profile from being removed; delete it again after a good send; nothing else");
}

void Moves() {
  Check(ReceivingProfileCanTakeIt(true, true, false), "a receiving Profile with its window and preferences, not being deleted, takes the move");
  Check(!ReceivingProfileCanTakeIt(true, true, true), "a receiving Profile whose deletion was confirmed while the move was under way takes nothing more: it is taken back, before pages are added and again before the old Profile loses the Space");
  Check(!ReceivingProfileCanTakeIt(false, true, false) && !ReceivingProfileCanTakeIt(true, false, false), "nor one whose window or preferences are gone");
  Check(MoveNeedsRollBack(true, true), "a Space in both registries after an interrupted move is taken back from the receiving Profile");
  Check(!MoveNeedsRollBack(false, true) && !MoveNeedsRollBack(true, false) && !MoveNeedsRollBack(false, false), "a move that was done, or that never wrote anything, is left as it is");
}

void SyncStates() {
  Check(SyncStateBeforeDelete(SyncView::kOff, false, 0) == SyncBeforeDelete::kOff && SyncStateBeforeDelete(SyncView::kOff, false, kStartWaits + 5) == SyncBeforeDelete::kOff, "phone sync turned off: nothing to send and nothing said");
  Check(SyncStateBeforeDelete(SyncView::kOn, true, 0) == SyncBeforeDelete::kSend, "running: the state is sent");
  Check(SyncStateBeforeDelete(SyncView::kStarting, true, 0) == SyncBeforeDelete::kWait && SyncStateBeforeDelete(SyncView::kStarting, true, kStartWaits - 1) == SyncBeforeDelete::kWait, "starting: the send waits for it");
  Check(SyncStateBeforeDelete(SyncView::kStarting, true, kStartWaits) == SyncBeforeDelete::kBehind, "starting for too long: a send that failed");
  Check(SyncStateBeforeDelete(SyncView::kOff, true, 0) == SyncBeforeDelete::kWait && SyncStateBeforeDelete(SyncView::kOff, true, kStartWaits) == SyncBeforeDelete::kBehind, "turned on but not started yet (the launch): wait, then a send that failed");
  Check(SyncStateBeforeDelete(SyncView::kError, true, 0) == SyncBeforeDelete::kBehind, "turned on and it did not start: a send that failed, at once");
}

void TheList() {
  DeletedList list;
  Check(SerializeDeletedList(list) != "" && ParseDeletedList(SerializeDeletedList(list)) == DeletedList(), "an empty list round-trips");
  Check(ParseDeletedList("") == DeletedList(), "no file is an empty list");
  Check(AddDeleted(&list, {kA, "Profile 2"}) && AddDeleted(&list, {kB, "Profile 3"}) && !AddDeleted(&list, {kA, "Profile 2"}) && list.size() == 2, "an id is on the list once");
  Check(AddDeleted(&list, {kA, "Profile 4"}) && list.size() == 2 && list[0].folder == "Profile 4", "added again with another folder, the folder is updated");
  const std::string text = SerializeDeletedList(list);
  Check(ParseDeletedList(text) == list, "the list round-trips");
  Check(!ParseDeletedList("{").has_value() && !ParseDeletedList("[]").has_value() && !ParseDeletedList("{\"v\":2,\"profiles\":[]}").has_value() && !ParseDeletedList("{\"v\":1}").has_value(), "text that is not a list is not one");
  Check(!ParseDeletedList("{\"v\":1,\"profiles\":[{\"id\":\"nope\",\"folder\":\"Profile 2\"}]}").has_value(), "an id that is not a lowercase UUID is refused");
  for (const char* folder : {"../x", "a/b", "..", ".", "", "a\\\\b"}) {
    Check(!ParseDeletedList(std::string("{\"v\":1,\"profiles\":[{\"id\":\"") + kA + "\",\"folder\":\"" + folder + "\"}]}").has_value(), "a folder that is not one plain name is refused");
  }
  Check(IsPlainFolderName("Profile 2") && IsPlainFolderName("Default") && !IsPlainFolderName("") && !IsPlainFolderName("a/b"), "a plain folder name");
  Check(DropDeleted(&list, kA) && list.size() == 1 && !DropDeleted(&list, kA), "an id comes off once");
}

void Reconciling() {
  const DeletedProfile a{kA, "Profile 2"};
  const FolderLink linked = FolderLink::kLinked;
  Check(ExistenceOf(a, false, std::nullopt, linked) == Existence::kGone, "no Profile in the folder: gone");
  Check(ExistenceOf(a, true, std::string(kA), linked) == Existence::kStillThere, "the folder holds it: it is still there");
  Check(ExistenceOf(a, true, std::string(kB), linked) == Existence::kGone && ExistenceOf(a, true, std::string(), linked) == Existence::kGone, "another Profile in the folder (or one with no id): it is gone, a new one reused the name");
  Check(ExistenceOf(a, true, std::nullopt, linked) == Existence::kUnknown, "a Profile whose id cannot be read: not decided");
  // A kept-apart folder of the same name that the Hub's own list does not link to the id is not the deleted Profile, whatever id it holds.
  Check(ExistenceOf(a, true, std::string(kA), FolderLink::kUnlinked) == Existence::kGone && ExistenceOf(a, true, std::nullopt, FolderLink::kUnlinked) == Existence::kGone, "a same-named folder the Hub does not link to the id does not count as the deleted Profile still existing");
  Check(ExistenceOf(a, true, std::string(kA), FolderLink::kNotRead) == Existence::kUnknown, "with the Hub's list of folders not read, nothing is decided");
  Check(LinkOf(a, true, {{kA, "Profile 2"}}) == FolderLink::kLinked && LinkOf(a, true, {{kA, "Profile 3"}}) == FolderLink::kUnlinked && LinkOf(a, true, {{kB, "Profile 2"}}) == FolderLink::kUnlinked && LinkOf(a, true, {}) == FolderLink::kUnlinked,
        "the Hub's list links an id to its own folder only");
  Check(LinkOf(a, false, {{kA, "Profile 2"}}) == FolderLink::kNotRead, "a list not read yet links nothing");
  const DeletedList list = {{kA, "Profile 2"}, {kB, "Profile 3"}, {"33333333-3333-4333-8333-333333333333", "Profile 4"}};
  const ReconcilePlan plan = PlanReconcile(list, [](const DeletedProfile& p) { return p.folder == "Profile 2" ? Existence::kStillThere : p.folder == "Profile 3" ? Existence::kGone : Existence::kUnknown; });
  Check(plan.unmark.size() == 1 && plan.unmark[0].id == kA && plan.forget.size() == 1 && plan.forget[0].id == kB && plan.later.size() == 1 && plan.later[0].folder == "Profile 4", "a start unmarks what exists, forgets what is gone and leaves the rest");
}

// ---------------------------------------------------------------- what is on disk at a crash --

// What a move changes, as the browser writes it: Local State (the journal's entry "J" and its mark "final"), each Profile's Preferences (its Spaces, its "dead:" ids and the "copies:" list of one taken back, the "kept:" pins it keeps
// saved), each Profile's session (the pages that are tabs of the Space) and the Hub ids ("at-receiving" once they are the receiving Profile's). Each has the value it has in memory and the values
// it has had since its last forced commit; a crash leaves on disk any of those for each, whatever the others have (the browser's own timers write any of them at any time: up to ten seconds after a
// change, half a second for a session). A forced commit is the only thing that says a value is on disk.
// The pages: "t" (a Today page of the Space: in its session only) and "p" (a pin: in the session and saved in Preferences). "u" and "q" are a page and a pin the person makes in the receiving Profile
// during a move or after one could not be saved. "n" is a pin the old Profile has that the move did not copy.
enum File { kLocal, kReceiving, kOld, kSession, kOldSession, kIds, kFiles };
using Registry = std::set<std::string>;
using Disk = std::array<Registry, kFiles>;

struct Files {
  Disk mem;
  std::array<std::vector<Registry>, kFiles> versions;
  std::array<size_t, kFiles> forced = {};
  void Start(const Disk& disk) {
    mem = disk;
    for (int f = 0; f < kFiles; ++f) versions[f] = {mem[f]};
  }
  void Changed(int f) {
    if (versions[f].back() != mem[f]) versions[f].push_back(mem[f]);
  }
  void Forced(int f) { forced[f] = versions[f].size() - 1; }
};

// Every disk a crash could leave now: each file with any of the values it may have.
void EachDisk(const Files& files, const std::function<void(const Disk&)>& look, Disk* disk, int f = 0) {
  if (f == kFiles) {
    look(*disk);
    return;
  }
  for (size_t v = files.forced[f]; v < files.versions[f].size(); ++v) {
    (*disk)[f] = files.versions[f][v];
    EachDisk(files, look, disk, f + 1);
  }
}

struct Ids {
  std::string old_id = "S", adopted = "S", own = "";  // `own`: the receiving Profile's Space that has the old id, when the move had to give the Space another
};

// What the browser does; the walk can be asked for what an earlier build did instead.
struct Rules {
  bool receiving_dead = true;  // a move taken back records the Space's id as dead in the write that removes it from the receiving Profile
  bool old_dead = true;        // and a finished one does the same in the old Profile
  bool final_mark = true;      // a start finishes a move whose entry is marked final (without it: it takes back whatever both Profiles hold)
  bool listed = true;          // the entry lists what the move copied (an entry of an earlier build does not)
  bool keeps_uncopied = true;  // the old Profile keeps a pin that did not go with the Space
};
Rules g_rules;

MoveJournalEntry EntryOf(const Ids& ids) {
  MoveJournalEntry entry{"Default", "Profile 2", ids.old_id, ids.adopted};
  if (g_rules.listed) entry.copied = std::vector<std::string>{"t", "p"};
  return entry;
}

// One step's writes. `goes_on`: the move goes on to add the pages (not when it has just found that the receiving Profile's commit did not hold); `fails`: the step's write does not reach the disk.
void Apply(Files* files, MoveStep step, const Ids& ids, bool fails, bool goes_on = true) {
  Disk& mem = files->mem;
  const auto commit = [&](File f) {
    if (!fails) files->Forced(f);
  };
  switch (step) {
    case MoveStep::kJournalWritten: mem[kLocal] = {"J"}; break;
    case MoveStep::kJournalCommitted: commit(kLocal); break;
    case MoveStep::kReceivingAdopted:
      mem[kReceiving].erase("dead:" + ids.adopted);
      mem[kReceiving].erase("copies:" + ids.adopted);
      mem[kReceiving].insert(ids.adopted);
      break;
    case MoveStep::kReceivingCommitted:
      commit(kReceiving);
      if (goes_on) {  // the pages are added now; their writers run on their own time
        mem[kSession].insert({"t", "p"});
        mem[kReceiving].insert("kept:p");
      }
      break;
    case MoveStep::kReceivingSessionWritten: commit(kSession); break;  // made to write now, and waited for (or the answer did not hold: SessionWriteHeld)
    case MoveStep::kFinalMarked: mem[kLocal].insert("final"); break;
    case MoveStep::kFinalCommitted: commit(kLocal); break;
    case MoveStep::kHubIdsMoved:
      if (!fails) {  // saved and read back
        mem[kIds] = {"at-receiving"};
        files->Changed(kIds);
        files->Forced(kIds);
      }
      break;
    case MoveStep::kOldRemoved: {  // one task: the Space, its tabs, the saved pins that went with it, and its id dead; a pin that did not go is kept (in Home)
      std::vector<MovePageSeen> old_pins, receiving_pins;
      for (const std::string page : {"p", "n"}) {
        if (mem[kOld].count("kept:" + page)) old_pins.push_back({page, "https://" + page, page});
        if (mem[kReceiving].count("kept:" + page)) receiving_pins.push_back({page, "https://" + page, page});
      }
      const std::set<std::string> went = PagesThatWent(EntryOf(ids).copied, old_pins, receiving_pins);
      for (const MovePageSeen& pin : old_pins) {
        if (!g_rules.keeps_uncopied || !RehomeKeptPin(pin.identity, ids.old_id, ids.old_id, went)) mem[kOld].erase("kept:" + pin.identity);
      }
      mem[kOld].erase(ids.old_id);
      if (g_rules.old_dead) mem[kOld].insert("dead:" + ids.old_id);
      mem[kOldSession].clear();
      break;
    }
    case MoveStep::kOldCommitted: commit(kOld); break;
    case MoveStep::kKeptInOld:  // the receiving Profile has lost the Space (deleted there, and that is on disk): the old one keeps it, and the Hub ids are given back
      mem[kReceiving].erase(ids.adopted);
      mem[kReceiving].erase("kept:p");
      mem[kSession].clear();
      mem[kIds].clear();
      for (const File f : {kReceiving, kSession, kIds}) {
        files->Changed(f);
        files->Forced(f);
      }
      break;
    case MoveStep::kFinalUnmarked:  // the Hub ids go back, saved, and then the mark comes off
      mem[kIds].clear();
      files->Changed(kIds);
      files->Forced(kIds);
      mem[kLocal].erase("final");
      break;
    case MoveStep::kFinalUnmarkCommitted: commit(kLocal); break;
    case MoveStep::kReceivingUndone:
      mem[kLocal].erase("final");  // (a mark that did not reach the disk is taken off in memory before the copy goes)
      mem[kReceiving].erase(ids.adopted);
      if (g_rules.receiving_dead) mem[kReceiving].insert("dead:" + ids.adopted);
      if (g_rules.listed) mem[kReceiving].insert("copies:" + ids.adopted);
      if (mem[kOld].count("kept:p")) mem[kReceiving].erase("kept:p");  // the old Profile keeps the pin: the copy of it goes
      break;
    case MoveStep::kUndoCommitted: commit(kReceiving); break;
    case MoveStep::kJournalCleared: mem[kLocal].clear(); break;
    case MoveStep::kClearCommitted: commit(kLocal); break;
  }
  for (int f = 0; f < kFiles; ++f) files->Changed(f);
}

// The start's repair, as the browser makes it: by the entry and the two registries on disk, in the steps of RepairSteps. `fails`: the step whose write does not reach the disk; the repair stops
// there and the entry stays. `look` sees every disk a crash inside it could leave.
void Repair(Disk* disk, const Ids& ids, const std::function<void(const Disk&)>& look = {}, std::optional<MoveStep> fails = std::nullopt) {
  if ((*disk)[kLocal].empty()) return;
  MoveJournalEntry entry = EntryOf(ids);
  entry.final = g_rules.final_mark && (*disk)[kLocal].count("final") > 0;
  Files files;
  files.Start(*disk);
  const std::optional<MoveRepair> what = RepairAtStart(entry, {true, false, (*disk)[kOld]}, {true, false, (*disk)[kReceiving]});
  if (!what) return;
  if (*what == MoveRepair::kClear && entry.final && (*disk)[kOld].count(ids.old_id)) {  // the Hub ids are given back first: read back, or the entry stays
    if (fails == MoveStep::kHubIdsMoved) return;
    files.mem[kIds].clear();
    files.Changed(kIds);
    files.Forced(kIds);
  }
  for (MoveStep step : RepairSteps(*what)) {
    const bool failed = fails == step;
    Apply(&files, step, ids, failed);
    if (look) {
      Disk inside;
      EachDisk(files, look, &inside);
    }
    if (failed) break;
  }
  *disk = files.mem;
}

// Whether a Profile shows a page after a start: it keeps it saved as a pin, or its session has its tab (shown in the Space, or in Home when the registry does not have that id and it is not dead or
// the sweep keeps the tab: DeadTabStays).
bool HasPage(const Disk& disk, File preferences, File session, const std::string& space, const std::string& page) {
  if (disk[preferences].count("kept:" + page)) return true;
  if (!disk[session].count(page)) return false;
  if (disk[preferences].count(space) || !disk[preferences].count("dead:" + space)) return true;
  base::DictValue copies;
  if (disk[preferences].count("copies:" + space)) copies.Set(space, base::ListValue().Append("t").Append("p"));
  return DeadTabStays(copies, space, page);
}
bool InOld(const Disk& disk, const Ids& ids, const std::string& page) {
  return HasPage(disk, kOld, kOldSession, ids.old_id, page);
}
bool InReceiving(const Disk& disk, const Ids& ids, const std::string& page) {
  return HasPage(disk, kReceiving, kSession, ids.adopted, page);
}

// lost: a page or the Space in neither Profile; both: in both after the start; new: what the person made in the receiving Profile, on disk at the crash and gone after the start.
struct Tally {
  int lost = 0, both = 0, fresh = 0, own = 0, journal = 0, twice = 0, ids = 0, points = 0;
  bool Clean() const { return lost == 0 && both == 0 && fresh == 0 && own == 0 && journal == 0 && twice == 0 && ids == 0; }
};
Tally g_tally;

void Judge(const Disk& crashed, const Ids& ids) {
  ++g_tally.points;
  Disk after = crashed;
  Repair(&after, ids);
  for (const char* page : {"t", "p"}) {
    if (!InOld(crashed, ids, page) && !InReceiving(crashed, ids, page)) ++g_tally.lost;  // (before the start has done anything)
    const int homes = InOld(after, ids, page) + InReceiving(after, ids, page);
    if (homes == 0) ++g_tally.lost;
    if (homes > 1) ++g_tally.both;
  }
  if (!crashed[kOld].count("kept:n") || !after[kOld].count("kept:n")) ++g_tally.lost;  // the pin that was not copied stays
  for (const char* page : {"u", "q"}) {
    if (InReceiving(crashed, ids, page) && !InReceiving(after, ids, page)) ++g_tally.fresh;
  }
  const bool old_has = after[kOld].count(ids.old_id) > 0, receiving_has = after[kReceiving].count(ids.adopted) > 0;
  if (!old_has && !receiving_has) ++g_tally.lost;
  if (old_has && receiving_has) ++g_tally.both;
  if (!ids.own.empty() && !after[kReceiving].count(ids.own)) ++g_tally.own;  // the receiving Profile's own Space was removed
  if (!after[kLocal].empty()) ++g_tally.journal;                               // the entry is still there
  if ((after[kIds].count("at-receiving") > 0) != receiving_has) ++g_tally.ids;  // the Hub ids are where the Space is
  Disk again = after;
  Repair(&again, ids);
  if (again != after) ++g_tally.twice;
}

bool IsCommit(MoveStep step) {
  return step == MoveStep::kJournalCommitted || step == MoveStep::kReceivingCommitted || step == MoveStep::kReceivingSessionWritten || step == MoveStep::kFinalCommitted ||
         step == MoveStep::kOldCommitted || step == MoveStep::kFinalUnmarkCommitted || step == MoveStep::kUndoCommitted || step == MoveStep::kClearCommitted;
}

// Walks every crash point of `steps` (each with every disk the browser's timers could have left) and every crash inside the repair made from it, with the repair's own saves failing too.
// `fail_at`: the index of a step whose commit does not reach the disk although its callback comes (Chromium answers after the pending I/O whether or not the write worked; -1 for none). With
// `recover` the move reads the file back, finds the commit is not there and takes the steps of RecoveryAfterUnheldCommit; without it the move goes on as if it was. `person_acts`: once the move
// has stopped, the person opens a page and makes a pin in the receiving Profile; `acts_after`: the same, right after the step of that index, while the move is under way.
Tally Walk(const std::vector<MoveStep>& steps, const Ids& ids, int fail_at = -1, bool recover = true, bool person_acts = false, int acts_after = -1) {
  g_tally = {};
  Files files;
  Disk start;
  start[kReceiving] = {ids.own.empty() ? std::string("T") : ids.own, "T"};
  start[kOld] = {ids.old_id, "U", "kept:p", "kept:n"};
  start[kOldSession] = {"t", "p"};
  files.Start(start);
  std::set<Disk> crashed, judged;  // (what is found of a disk depends on the disk alone: each is looked at once)
  const std::function<void(const Disk&)> look = [&](const Disk& disk) {
    if (judged.insert(disk).second) Judge(disk, ids);
  };
  const auto crash = [&]() {
    Disk disk;
    EachDisk(files, [&](const Disk& now) {
      if (!crashed.insert(now).second) return;
      look(now);
      for (std::optional<MoveStep> fails : {std::optional<MoveStep>(), std::optional<MoveStep>(MoveStep::kHubIdsMoved), std::optional<MoveStep>(MoveStep::kOldCommitted)}) {
        Disk repaired = now;
        Repair(&repaired, ids, look, fails);
      }
    }, &disk);
  };
  const auto act = [&]() {
    files.mem[kSession].insert({"u", "q"});
    files.mem[kReceiving].insert("kept:q");
    files.Changed(kSession);
    files.Changed(kReceiving);
    crash();
  };
  crash();  // before the first step
  for (size_t i = 0; i < steps.size(); ++i) {
    const bool fails = static_cast<int>(i) == fail_at && (IsCommit(steps[i]) || steps[i] == MoveStep::kHubIdsMoved);
    Apply(&files, steps[i], ids, fails, /*goes_on=*/!fails || !recover);
    crash();
    if (static_cast<int>(i) == acts_after) act();
    if (fails && recover) {
      if (steps[i] == MoveStep::kFinalUnmarkCommitted) {  // the mark stays: it is set again, written and waited for
        files.mem[kLocal].insert("final");
        files.Changed(kLocal);
        crash();
        files.Forced(kLocal);
        crash();
      }
      for (MoveStep step : RecoveryAfterUnheldCommit(steps[i])) {
        Apply(&files, step, ids, false);
        crash();
      }
      break;
    }
  }
  if (person_acts) act();
  return g_tally;
}

// Every legal sequence of steps, from the start to the end: a move that finishes, those taken back at each point, and those that stop before the receiving Profile has anything.
void Paths(std::optional<MoveStep> last, std::vector<MoveStep>* path, std::vector<std::vector<MoveStep>>* out) {
  if (last && *last == MoveStep::kClearCommitted) {
    out->push_back(*path);
    return;
  }
  for (int i = 0; i <= static_cast<int>(MoveStep::kClearCommitted); ++i) {
    const MoveStep next = static_cast<MoveStep>(i);
    if (!MoveStepMayFollow(last, next) || (!last && next != MoveStep::kJournalWritten)) continue;
    path->push_back(next);
    Paths(next, path, out);
    path->pop_back();
  }
}

int IndexOf(const std::vector<MoveStep>& steps, MoveStep step) {
  return static_cast<int>(std::find(steps.begin(), steps.end(), step) - steps.begin());
}

void TheWritesOfAMove() {
  using S = MoveStep;
  // The order of a move's writes is safe at every crash point, whichever ids the Space has in the two Profiles.
  struct Case {
    const char* name;
    Ids ids;
  };
  const Case cases[] = {{"the receiving Profile does not have the id", {"S", "S", ""}}, {"the receiving Profile already has a Space with that id (the moved one is given another)", {"S", "S2", "S"}}};
  const std::vector<MoveStep> moved = MoveSteps(true);
  const std::vector<MoveStep> until_final(moved.begin(), moved.begin() + IndexOf(moved, S::kFinalCommitted) + 1);
  for (const Case& c : cases) {
    for (const bool completed : {true, false}) {
      const Tally t = Walk(MoveSteps(completed), c.ids);
      const std::string what = std::string(completed ? "a move that finishes" : "a move taken back") + ", " + c.name;
      Check(t.points > 5, (what + ": the crash points are walked").c_str());
      Check(t.lost == 0, (what + ": no page and no Space is ever in neither Profile").c_str());
      Check(t.both == 0, (what + ": nor in both, once the start has put it right").c_str());
      Check(t.own == 0, (what + ": the receiving Profile's own Space is never removed").c_str());
      Check(t.journal == 0, (what + ": the journal is empty after the repair").c_str());
      Check(t.twice == 0, (what + ": a second repair changes nothing").c_str());
      Check(t.ids == 0, (what + ": the Hub ids end where the Space is").c_str());
    }
    // The old Profile's removal cannot be saved, and the person goes on in the receiving Profile: nothing they make there is lost, and each page ends in one Profile.
    Check(Walk(moved, c.ids, IndexOf(moved, S::kOldCommitted), /*recover=*/true, /*person_acts=*/true).Clean(),
          (std::string("the old Profile cannot be saved and the person opens a page and makes a pin in the receiving one, ") + c.name + ": the start finishes the move and loses nothing").c_str());
    // The Hub ids cannot be saved and cannot be given back either: the mark stays, both keep the Space, and the start finishes the move.
    Check(Walk(until_final, c.ids, -1, true, /*person_acts=*/true).Clean(), (std::string("a move left marked final with the old Profile untouched, ") + c.name + ": the start finishes it").c_str());
    // The final mark cannot be saved: taken back, whether or not the mark reached the disk after all.
    Check(Walk(moved, c.ids, IndexOf(moved, S::kFinalCommitted)).Clean(), (std::string("a final mark that did not hold takes the move back, ") + c.name).c_str());
    // And every legal sequence, the ones that stop on the way too.
    std::vector<std::vector<MoveStep>> all;
    std::vector<MoveStep> path;
    Paths(std::nullopt, &path, &all);
    Check(all.size() == 9, "there are nine legal sequences of steps: two that stop before the receiving Profile has the Space (before and after the journal's commit), four taken back before the point of no return (before the receiving commit, after it, after its session was written, after the mark that did not hold), one taken back after the Hub ids could not be saved, one that leaves the Space in the old Profile because the receiving one lost it, and one that finishes");
    bool clean = true;
    for (const std::vector<MoveStep>& steps : all) clean = Walk(steps, c.ids).Clean() && clean;
    Check(clean, (std::string("every legal sequence, ") + c.name + ": nothing lost, in both, removed or left, and the Hub ids with the Space").c_str());
  }
  // The legal sequences include the two the move uses.
  std::vector<std::vector<MoveStep>> all;
  std::vector<MoveStep> path;
  Paths(std::nullopt, &path, &all);
  Check(std::find(all.begin(), all.end(), MoveSteps(true)) != all.end() && std::find(all.begin(), all.end(), MoveSteps(false)) != all.end(), "a move and a move taken back are legal sequences");
  Check(std::find(all.begin(), all.end(), RepairSteps(MoveRepair::kRollBack)) == all.end(), "(the repair is not one of a move's: it has its own start)");
  Check(MoveStepMayFollow(std::nullopt, RepairSteps(MoveRepair::kRollBack).front()) && MoveStepMayFollow(std::nullopt, RepairSteps(MoveRepair::kFinish).front()) &&
            MoveStepMayFollow(std::nullopt, RepairSteps(MoveRepair::kClear).front()),
        "a repair may start at the undo, at the Hub ids or at the clear");
  for (MoveRepair what : {MoveRepair::kClear, MoveRepair::kRollBack, MoveRepair::kFinish, MoveRepair::kComplete}) {
    MoveWrites writes = MoveWrites::ForRepair();
    bool legal = true;
    for (MoveStep step : RepairSteps(what)) legal = writes.Take(step) && legal;
    Check(legal && !writes.JournalHeld(), "each repair is a legal sequence that ends with the entry cleared");
  }

  // A commit whose write does not reach the disk although its callback comes (the receiving Profile's Preferences cannot be written, say). The move reads the file back, finds it is not there, and
  // takes RecoveryAfterUnheldCommit: at every such failure, in every legal sequence, with and without an id collision, nothing is lost.
  for (const Case& c2 : cases) {
    std::vector<std::vector<MoveStep>> every;
    std::vector<MoveStep> walk_path;
    Paths(std::nullopt, &walk_path, &every);
    int failures_walked = 0;
    bool clean = true;
    for (const std::vector<MoveStep>& steps : every) {
      for (size_t i = 0; i < steps.size(); ++i) {
        if (!IsCommit(steps[i])) continue;
        clean = Walk(steps, c2.ids, static_cast<int>(i), /*recover=*/true, /*person_acts=*/steps[i] == S::kOldCommitted || steps[i] == S::kFinalUnmarkCommitted).Clean() && clean;
        ++failures_walked;
      }
    }
    Check(failures_walked >= 10 && clean, (std::string("a commit that fails with its callback, at every step of every sequence, ") + c2.name + ": nothing lost, in both, removed or left").c_str());
  }
  // The first build went on as if the commit had held: the same walk finds the Space lost (the receiving Profile's write failed, then the old Profile's removal and the entry's clearing went
  // through), and in both registries with no entry to say so (the old Profile's removal failed, then the entry was cleared).
  Check(Walk(moved, {"S", "S", ""}, IndexOf(moved, S::kReceivingCommitted), /*recover=*/false).lost > 0, "going on after the receiving Profile's write failed loses the Space: the walk sees it");
  Check(Walk(moved, {"S", "S", ""}, IndexOf(moved, S::kOldCommitted), /*recover=*/false).both > 0, "going on after the old Profile's removal failed leaves the Space in both with no entry: the walk sees it");

  // Issue #123, the build before the final mark: no mark, no dead id in the old Profile, and a start that takes back whatever both Profiles hold.
  {
    const std::vector<MoveStep> marked_never = {S::kJournalWritten, S::kJournalCommitted, S::kReceivingAdopted, S::kReceivingCommitted, S::kReceivingSessionWritten,
                                                S::kOldRemoved,     S::kOldCommitted,     S::kJournalCleared,   S::kClearCommitted};
    g_rules = {/*receiving_dead=*/true, /*old_dead=*/false, /*final_mark=*/false, /*listed=*/false};
    Check(Walk(marked_never, {"S", "S", ""}, IndexOf(marked_never, S::kOldCommitted), /*recover=*/true, /*person_acts=*/true).fresh > 0,
          "a start that takes back a move whose old Profile could not be saved throws away what the person made in the receiving Profile since: the walk sees it");
    Check(Walk(marked_never, {"S", "S", ""}).both > 0, "a journal cleared while the old Profile's session still has the tabs brings them back into its Home: the walk sees it");
    g_rules = {/*receiving_dead=*/true, /*old_dead=*/false, /*final_mark=*/true};
    Check(Walk(moved, {"S", "S", ""}).both > 0, "without the old Profile's dead id a finished move does the same: the walk sees it");
    g_rules = {};
  }
  // What a commit has to have put on disk, and what is done when it did not.
  MoveDisk disk;
  Check(!CommitHeld(S::kJournalCommitted, disk) && !CommitHeld(S::kReceivingCommitted, disk) && !CommitHeld(S::kFinalCommitted, disk) && !CommitHeld(S::kOldCommitted, disk) && CommitHeld(S::kUndoCommitted, disk) &&
            CommitHeld(S::kClearCommitted, disk),
        "nothing on disk: no commit that was to put something there held");
  disk = {true, true, false, true};
  Check(!CommitHeld(S::kJournalCommitted, disk) && CommitHeld(S::kReceivingCommitted, disk) && CommitHeld(S::kOldCommitted, disk) && !CommitHeld(S::kFinalCommitted, disk) && !CommitHeld(S::kUndoCommitted, disk) &&
            !CommitHeld(S::kClearCommitted, disk),
        "the receiving Profile's copy and the old Profile's loss on disk: those commits held, and a move does not begin from there");
  disk = {true, true, false, false};
  Check(!CommitHeld(S::kOldCommitted, disk), "the Space gone from the old Profile's file with its id not dead there: the loss did not hold");
  disk = {true, true, true};
  Check(!CommitHeld(S::kOldCommitted, disk) && CommitHeld(S::kFinalCommitted, disk) && CommitHeld(S::kFinalUnmarkCommitted, disk), "the old Profile still holding the Space on disk: its removal did not hold, the mark does");
  disk = {false, true, true};
  Check(!CommitHeld(S::kFinalCommitted, disk) && !CommitHeld(S::kFinalUnmarkCommitted, disk), "an entry that is not on disk as written: neither the mark nor its removal held");
  disk = {true, false, false};
  Check(!CommitHeld(S::kJournalCommitted, disk), "the entry on disk and the Space not in the old Profile's file (its write failed): the move does not begin");
  disk = {true, false, true};
  Check(CommitHeld(S::kJournalCommitted, disk) && !CommitHeld(S::kReceivingCommitted, disk) && !CommitHeld(S::kFinalCommitted, disk), "the receiving Profile without the Space on disk: its commit did not hold, and nothing is final");
  for (MoveStep failed : {S::kJournalCommitted, S::kReceivingCommitted, S::kReceivingSessionWritten, S::kFinalCommitted}) {
    // from the step before the failed commit (or the session write that did not hold), every recovery step is one that may follow
    std::optional<MoveStep> at = failed == S::kJournalCommitted            ? S::kJournalWritten
                                 : failed == S::kReceivingCommitted       ? S::kReceivingAdopted
                                 : failed == S::kReceivingSessionWritten  ? S::kReceivingCommitted
                                                                          : S::kFinalMarked;
    bool legal = true;
    for (MoveStep step : RecoveryAfterUnheldCommit(failed)) {
      legal = legal && MoveStepMayFollow(at, step);
      at = step;
    }
    Check(legal && at == S::kClearCommitted, "the recovery after a commit that did not hold is a legal sequence that ends with the entry cleared and committed");
  }
  Check(RecoveryAfterUnheldCommit(S::kOldCommitted).empty() && RecoveryAfterUnheldCommit(S::kUndoCommitted).empty() && RecoveryAfterUnheldCommit(S::kFinalUnmarkCommitted).empty(),
        "a loss that cannot be undone, or a mark that cannot be taken off, leaves the entry for the next start");
  // The files as text.
  const MoveJournalEntry written{"Default", "Profile 1", "11111111-1111-4111-8111-111111111111", "22222222-2222-4222-8222-222222222222"};
  // The three files together. A Profile made for the move has no Preferences file until Chromium first writes it: it holds no Space, and the entry held all the same. Any other file that says nothing
  // stops the step.
  {
    const std::string with_entry = "{\"crescent\":{\"pending_space_moves\":[{\"source\":\"Default\",\"target\":\"Profile 1\",\"space\":\"11111111-1111-4111-8111-111111111111\",\"adopted\":\"22222222-2222-4222-8222-222222222222\"}]}}";
    const MoveFile entry_file{with_entry}, empty{"{}"}, old_file{"{\"crescent\":{\"workspace_registry\":{\"version\":1,\"spaces\":[{\"id\":\"11111111-1111-4111-8111-111111111111\",\"name\":\"Home\"}]}}}"}, missing{std::nullopt, true}, unread, broken{"{\"cresc"};
    const auto fresh = MoveDiskFrom(written, entry_file, missing, old_file);
    Check(fresh && CommitHeld(MoveStep::kJournalCommitted, *fresh) && !CommitHeld(MoveStep::kReceivingCommitted, *fresh) && !CommitHeld(MoveStep::kOldCommitted, *fresh),
          "a receiving Profile with no Preferences file yet: the entry held, and the Profile has no Space");
    const auto cleared = MoveDiskFrom(written, empty, missing, empty);
    Check(cleared && CommitHeld(MoveStep::kClearCommitted, *cleared) && CommitHeld(MoveStep::kUndoCommitted, *cleared), "the entry taken out again with that file still missing: it held");
    Check(!MoveDiskFrom(written, entry_file, unread, empty) && !MoveDiskFrom(written, entry_file, broken, empty), "a receiving Profile's file that is there and says nothing stops the step");
    Check(!MoveDiskFrom(written, missing, empty, empty) && !MoveDiskFrom(written, entry_file, empty, missing) && !MoveDiskFrom(written, broken, empty, empty) && !MoveDiskFrom(written, entry_file, empty, broken),
          "Local State and the old Profile's file are never taken as empty");
    const MoveFile dead_file{"{\"crescent\":{\"dead_spaces\":[\"11111111-1111-4111-8111-111111111111\"]}}"};
    const auto lost_it = MoveDiskFrom(written, entry_file, empty, dead_file);
    Check(lost_it && lost_it->old_marked_dead && !lost_it->old_has_space && fresh && !fresh->old_marked_dead, "the old Profile's file says whether the Space's id is dead there");
  }
  // The mark in Local State: set, read back as part of the entry, and taken off.
  {
    base::ListValue pending;
    pending.Append(MoveJournalDict(written));
    MoveJournalEntry marked = written;
    marked.final = true;
    Check(MarkMoveEntry(pending, written, true) && ParseMoveJournalEntry(pending[0]) == marked && !MarkMoveEntry(pending, written, true), "the mark is set on the entry, which is then another one");
    Check(MarkMoveEntry(pending, marked, false) && ParseMoveJournalEntry(pending[0]) == written, "and taken off again");
    base::DictValue typed = MoveJournalDict(written);
    typed.Set("final", "yes");
    Check(!ParseMoveJournalEntry(base::Value(std::move(typed))), "a mark that is not true or false leaves the entry alone");
    const std::string marked_text = "{\"crescent\":{\"pending_space_moves\":[{\"source\":\"Default\",\"target\":\"Profile 1\",\"space\":\"11111111-1111-4111-8111-111111111111\",\"adopted\":\"22222222-2222-4222-8222-222222222222\",\"final\":true}]}}";
    Check(LocalStateHasEntry(marked_text, marked) && !LocalStateHasEntry(marked_text, written), "the file is read for the entry with its mark");
  }
  Check(LocalStateHasEntry("{\"crescent\":{\"pending_space_moves\":[{\"source\":\"Default\",\"target\":\"Profile 1\",\"space\":\"11111111-1111-4111-8111-111111111111\",\"adopted\":\"22222222-2222-4222-8222-222222222222\"}]}}", written),
        "Local State's text with the entry has it");
  Check(!LocalStateHasEntry("{\"crescent\":{\"pending_space_moves\":[]}}", written) && !LocalStateHasEntry("{}", written) && !LocalStateHasEntry("not json", written) &&
            !LocalStateHasEntry("{\"crescent\":{\"pending_space_moves\":[{\"source\":\"Default\",\"target\":\"Profile 1\",\"space\":\"11111111-1111-4111-8111-111111111111\",\"adopted\":\"other\"}]}}", written),
        "a text without it, or with another's, or damaged, does not");
  Check(PreferencesHaveSpace("{\"crescent\":{\"workspace_registry\":{\"version\":1,\"spaces\":[{\"id\":\"a\",\"name\":\"Home\"},{\"id\":\"b\",\"name\":\"Reading\"}]}}}", "b") &&
            !PreferencesHaveSpace("{\"crescent\":{\"workspace_registry\":{\"version\":1,\"spaces\":[{\"id\":\"a\",\"name\":\"Home\"}]}}}", "b") && !PreferencesHaveSpace("{}", "b") && !PreferencesHaveSpace("", "b"),
        "a Preferences text has the Space when its registry lists the id");
  Check(PreferencesHaveDeadSpace("{\"crescent\":{\"dead_spaces\":[\"a\",\"b\"]}}", "b") && !PreferencesHaveDeadSpace("{\"crescent\":{\"dead_spaces\":[\"a\"]}}", "b") && !PreferencesHaveDeadSpace("{}", "b"),
        "and has its id dead when the list names it");
  // Which pages are still as they were copied when the old Profile loses the Space.
  Check(StillAsCopied({{"a", "https://a/"}, {"b", "https://b/"}, {"c", "https://c/"}}, {{"a", "https://a/"}, {"b", "https://elsewhere/"}, {"d", "https://d/"}}) == std::set<std::string>({"a", "c"}),
        "a page taken elsewhere since it was copied stays, and so does a new one; one as it was, or gone, goes");

  // The moved pins are in the receiving Profile's tab strip and its session writer saves them on a half-second timer: a move that lets the old Profile lose the Space before the session is written (the
  // order of the build under the third review) has a crash point with the Space in the receiving Profile and the pages nowhere. The walk sees it; with the forced write it does not.
  {
    std::vector<MoveStep> without_session = moved;
    std::erase(without_session, S::kReceivingSessionWritten);
    Check(Walk(without_session, {"S", "S", ""}).lost > 0, "without the forced session write, the walk finds a crash that leaves the Space in the receiving Profile without its pages");
    Check(Walk(moved, {"S", "S", ""}).lost == 0, "with it, no crash point does");
    // The third review's session cases. A forced write that did not hold (the backend answered while an encrypted append waited in memory for the key, or reported an error): the move does not go on.
    const int session_index = IndexOf(moved, S::kReceivingSessionWritten);
    Check(Walk(moved, {"S", "S", ""}, session_index, /*recover=*/true).Clean(), "a session write that did not hold stops the move and takes it back: nothing lost, in both or left, at any crash point");
    Check(Walk(moved, {"S", "S", ""}, session_index, /*recover=*/false).lost > 0, "going on as if it had held (the old reading of the backend's answer, with the append still queued) loses the pages: the walk sees it");
    // The old rollback removed the receiving registry's copy and left the pins its session had: they come back in Home.
    std::vector<MoveStep> sequence(moved.begin(), moved.begin() + session_index + 1);
    for (MoveStep step : {S::kReceivingUndone, S::kUndoCommitted, S::kJournalCleared, S::kClearCommitted}) sequence.push_back(step);
    g_rules.receiving_dead = false;
    Check(Walk(sequence, {"S", "S", ""}).both > 0, "a rollback that only removes the receiving Space (the old one) leaves restored pages that resolve to Home: the walk sees it");
    g_rules = {};
    Check(Walk(sequence, {"S", "S", ""}).both == 0, "with the id marked dead in the same write, none is left");
    const auto session_at = std::find(moved.begin(), moved.end(), S::kReceivingSessionWritten);
    const auto marked_at = std::find(moved.begin(), moved.end(), S::kFinalCommitted);
    const auto ids_at = std::find(moved.begin(), moved.end(), S::kHubIdsMoved);
    const auto removed_at = std::find(moved.begin(), moved.end(), S::kOldRemoved);
    Check(removed_at != moved.end() && session_at < marked_at && marked_at < ids_at && ids_at < removed_at,
          "in the steps the move takes, the session is written, the move marked final and the Hub ids moved before the old Profile loses the Space");
  }
  // What the browser did before this order (the journal and the two changes, nothing forced) is found to lose the Space and to leave it in both: the walk can see the faults.
  const std::vector<MoveStep> before = {S::kJournalWritten, S::kReceivingAdopted, S::kOldRemoved, S::kJournalCleared};
  const Tally unforced = Walk(before, {"S", "S", ""});
  Check(unforced.lost > 0 && unforced.both > 0, "with nothing forced, the walk finds the Space in neither registry and in both");
  const Tally collided = Walk(before, {"S", "S2", "S"});
  Check(collided.own > 0 || collided.lost > 0, "and the receiving Profile's own Space removed or the moved one lost, when the ids collide");

  // MoveWrites refuses a step out of order.
  const auto accepts = [](std::vector<MoveStep> steps) {
    MoveWrites writes;
    for (MoveStep step : steps) {
      if (!writes.Take(step)) return false;
    }
    return true;
  };
  const std::vector<MoveStep> ready = {S::kJournalWritten, S::kJournalCommitted, S::kReceivingAdopted, S::kReceivingCommitted, S::kReceivingSessionWritten};
  const auto after_ready = [&](std::initializer_list<MoveStep> more) {
    std::vector<MoveStep> steps = ready;
    steps.insert(steps.end(), more);
    return accepts(steps);
  };
  Check(accepts(MoveSteps(true)) && accepts(MoveSteps(false)), "the writes of a move are accepted in order");
  Check(!accepts({S::kReceivingAdopted}) && !accepts({S::kJournalWritten, S::kReceivingAdopted}), "the receiving Profile is not written before the journal is committed");
  Check(!accepts({S::kJournalWritten, S::kJournalCommitted, S::kReceivingAdopted, S::kOldRemoved}), "the old Profile loses the Space only after the receiving Profile's disk has it");
  Check(!accepts({S::kJournalWritten, S::kJournalCommitted, S::kReceivingAdopted, S::kReceivingCommitted, S::kFinalMarked}), "a move is final only after the moved pins are in the receiving Profile's session on disk");
  Check(!after_ready({S::kOldRemoved}) && !after_ready({S::kFinalMarked, S::kOldRemoved}) && !after_ready({S::kFinalMarked, S::kFinalCommitted, S::kOldRemoved}),
        "the old Profile loses the Space only after the final mark is on disk and the Hub ids have moved");
  Check(!after_ready({S::kFinalMarked, S::kFinalCommitted, S::kHubIdsMoved, S::kOldRemoved, S::kJournalCleared}), "the journal is cleared only after the old Profile's removal is committed");
  Check(!after_ready({S::kFinalMarked, S::kFinalCommitted, S::kReceivingUndone}) && !after_ready({S::kFinalMarked, S::kFinalCommitted, S::kHubIdsMoved, S::kOldRemoved, S::kOldCommitted, S::kReceivingUndone}),
        "a move that is final on disk is not taken back without the mark coming off first");
  Check(!after_ready({S::kReceivingUndone, S::kFinalMarked}), "nor is one taken back and finished");
  Check(after_ready({S::kReceivingUndone, S::kUndoCommitted, S::kJournalCleared, S::kClearCommitted}), "a move taken back after the session was written undoes the receiving Profile's copy");
  Check(accepts({S::kJournalWritten, S::kJournalCommitted, S::kJournalCleared, S::kClearCommitted}), "a move that stops before the receiving Profile has the Space only clears its entry");
  MoveWrites writes;
  writes.Take(S::kJournalWritten);
  writes.Take(S::kJournalCommitted);
  Check(!writes.ReceivingHoldsIt() && writes.JournalHeld(), "with the journal committed the receiving Profile holds nothing yet");
  writes.Take(S::kReceivingAdopted);
  Check(writes.ReceivingHoldsIt() && !writes.OldProfileLostIt(), "after the adoption it holds the Space and the old Profile has not lost it");
  writes.Take(S::kReceivingCommitted);
  Check(!writes.Take(S::kFinalMarked), "the mark does not follow the commit of the receiving Profile's registry: the pins first");
  writes.Take(S::kReceivingSessionWritten);
  writes.Take(S::kFinalMarked);
  Check(writes.MarkedFinal() && !writes.ReceivingHoldsIt() && !MoveStepMayFollow(S::kFinalMarked, S::kReceivingUndone) && SettleSteps(writes, false, false).empty(),
        "with the mark on its way to disk the copy is not taken back before the mark is off the disk again");
  writes.Take(S::kFinalCommitted);
  Check(writes.MarkedFinal() && !writes.ReceivingHoldsIt() && !writes.OldProfileLostIt() && SettleSteps(writes, false, false).empty(), "with the mark on disk, settling leaves the entry for the start to finish");
  writes.Take(S::kHubIdsMoved);
  Check(writes.MarkedFinal() && !writes.OldProfileLostIt(), "so it is with the Hub ids moved");
  writes.Take(S::kOldRemoved);
  Check(!writes.ReceivingHoldsIt() && writes.OldProfileLostIt(), "after the removal the old Profile has lost it");
  writes.Take(S::kOldCommitted);
  writes.Take(S::kJournalCleared);
  writes.Take(S::kClearCommitted);
  Check(!writes.JournalHeld(), "after the clear the journal is gone");
  Check(!MoveWrites().JournalHeld() && MoveWrites::ForRepair().JournalHeld(), "a move that wrote nothing has no entry to clear; a repair starts with one");
  MoveWrites repair = MoveWrites::ForRepair();
  Check(repair.Take(S::kReceivingUndone) && repair.Take(S::kUndoCommitted) && repair.Take(S::kJournalCleared) && repair.Take(S::kClearCommitted) && !repair.JournalHeld(), "a repair undoes, commits, clears and commits");

  MoveJournalEntry entry{"Default", "Profile 2", "11111111-1111-4111-8111-111111111111", "22222222-2222-4222-8222-222222222222"};
  Check(IsValidMoveJournalEntry(entry), "an entry with plain folders and two ids is valid");
  MoveJournalEntry bad = entry;
  bad.adopted = "";
  Check(!IsValidMoveJournalEntry(bad), "an entry with no adopted id is refused: there is nothing to say what to take out");
  bad = entry;
  bad.target = "../Profile 2";
  Check(!IsValidMoveJournalEntry(bad), "a folder that is not one plain name is refused");
  bad = entry;
  bad.target = bad.source;
  Check(!IsValidMoveJournalEntry(bad), "a move to the Profile it came from is refused");
  bad = entry;
  bad.space = "";
  Check(!IsValidMoveJournalEntry(bad), "an entry that does not name the Space is refused");
  Check(RepairOf(true, true) == MoveRepair::kRollBack && RepairOf(true, false) == MoveRepair::kClear && RepairOf(false, true) == MoveRepair::kComplete && RepairOf(false, false) == MoveRepair::kClear,
        "a move not marked final (an earlier build's entry has no mark) is taken back when both Profiles hold the Space, and completed when only the receiving one does");
  Check(RepairOf(true, true, true) == MoveRepair::kFinish && RepairOf(true, false, true) == MoveRepair::kClear && RepairOf(false, true, true) == MoveRepair::kComplete &&
            RepairOf(false, false, true) == MoveRepair::kClear,
        "a final one is finished, never taken back; when the receiving Profile does not have the Space, the old one keeps it");
  {
    const std::optional<MoveJournalEntry> older = ParseMoveJournalEntry(base::Value(base::DictValue().Set("source", "Default").Set("target", "Profile 2").Set("space", "a").Set("adopted", "a")));
    Check(older && !older->final && RepairEntryOf(*older, {"a"}, {"a"}) == MoveRepair::kRollBack, "a journal entry of an older build has no mark and is taken back as before");
  }
}

// ---------------------------------------------------------------- a second move while the first is not settled (issue #123) --

// A->B saves B's copy and cannot save A's removal: the entry stays and the move is over. A move of B's copy on to C used to go through (moves were kept apart by the Profile they start from);
// after a restart A has the Space on disk and B does not, so A's entry is only cleared, and A and C both keep it. With SpaceIsMoving the second move is refused until the start has settled it.
void ASecondMove() {
  for (const Ids& ids : {Ids{"S", "S", ""}, Ids{"S", "S2", "S"}}) {
    MoveJournalEntry entry = EntryOf(ids);
    entry.final = true;
    base::ListValue pending;
    pending.Append(MoveJournalDict(entry));
    const auto copies_after = [&](bool refuse_what_an_entry_names) {
      Registry a = {ids.old_id}, b = {ids.adopted}, c;  // as the disks have them: A's removal was never written
      if (!ids.own.empty()) b.insert(ids.own);
      if (!refuse_what_an_entry_names || !SpaceIsMoving(pending, entry.target, ids.adopted)) {
        b.erase(ids.adopted);
        c.insert(ids.adopted);
      }
      if (RepairEntryOf(entry, a, b) == MoveRepair::kFinish) a.erase(ids.old_id);
      return a.count(ids.old_id) + b.count(ids.adopted) + c.count(ids.adopted);
    };
    Check(copies_after(false) == 2, "the old rule lets the receiving Profile's copy be moved on, and a restart leaves the Space in two Profiles: the walk sees it");
    Check(copies_after(true) == 1, "a Space a pending entry names is not moved on: one copy after the restart");
    Check(SpaceIsMoving(pending, entry.source, ids.old_id) && SpaceIsMoving(pending, entry.target, ids.adopted), "the entry holds the Space in both Profiles, each under its own id");
    if (!ids.own.empty()) Check(!SpaceIsMoving(pending, entry.target, ids.own), "the receiving Profile's own Space with the old id is not held");
    const auto live = [](const MoveJournalEntry&) { return true; };
    const auto over = [](const MoveJournalEntry&) { return false; };
    Check(SpaceIsMoving(pending, entry.source, ids.old_id, live) && SpaceIsMoving(pending, entry.target, ids.adopted, live) && SpaceIsMoving(pending, entry.source, "", live) &&
              SpaceIsMoving(pending, entry.target, "", live) && !SpaceIsMoving(pending, "Profile 3", "", live),
          "while the move is being settled neither copy of the Space nor either Profile is deleted");
    Check(!SpaceIsMoving(pending, entry.source, ids.old_id, over) && !SpaceIsMoving(pending, entry.source, "", over), "and they may be once it is over, entry or not");
    Check(!SpaceIsMoving(pending, "Profile 3", ids.adopted) && !SpaceIsMoving(base::ListValue(), entry.target, ids.adopted), "another Profile's Space is not held, and nothing is once the entry is cleared");
  }
  Check(Has(UnsettledMoveNote(), u"finish it the next time it starts") && Has(UnsettledMoveNote(), u"disk is not full") && !Has(UnsettledMoveNote(), u"Mac"), "the note says what happens next, in our own words");
}

// ---------------------------------------------------------------- the third round of issue #123 --

void OnlyWhatIsSafeLeavesTheOldProfile() {
  // A Profile that cannot be read at the start keeps the entry: it is not one without the Space.
  MoveJournalEntry entry = EntryOf(Ids());
  entry.final = true;
  const MoveProfileFacts has{true, false, {"S"}}, locked{true, true, {}}, gone;
  Check(RepairAtStart(entry, has, has) == MoveRepair::kFinish && !RepairAtStart(entry, has, locked) && !RepairAtStart(entry, locked, has),
        "a Profile whose Preferences cannot be read keeps the entry for the next start");
  Check(RepairAtStart(entry, gone, locked) == MoveRepair::kClear && RepairAtStart(entry, has, gone) == MoveRepair::kClear, "a Profile that is gone leaves only the entry to clear");
  Check(IsUnreadableFile({std::nullopt, false}) && IsUnreadableFile({"{\"cr"}) && !IsUnreadableFile({std::nullopt, true}) && !IsUnreadableFile({"{}"}),
        "a file that is there and says nothing is unreadable; a missing one is not");

  // The Hub ids.
  Check(AfterIdsTransfer(IdsTransfer::kSaved, true) == AfterIds::kGoOn && AfterIdsTransfer(IdsTransfer::kUnreadable, true) == AfterIds::kGoOn &&
            AfterIdsTransfer(IdsTransfer::kUnreadable, false) == AfterIds::kGoOn,
        "saved ids, and an ids file that cannot be read, let the move go on");
  Check(AfterIdsTransfer(IdsTransfer::kNotSaved, true) == AfterIds::kGiveBack && AfterIdsTransfer(IdsTransfer::kNotSaved, false) == AfterIds::kLeave &&
            AfterIdsTransfer(IdsTransfer::kNoAnswer, true) == AfterIds::kLeave,
        "ids that did not save are given back when they can be; with no answer the move is left for the next start");

  // The receiving Profile loses the Space while the Hub ids are being saved: the old one keeps all of it.
  for (const Ids& ids : {Ids{"S", "S", ""}, Ids{"S", "S2", "S"}}) {
    Files files;
    Disk start;
    start[kReceiving] = {ids.own.empty() ? std::string("T") : ids.own, "T"};
    start[kOld] = {ids.old_id, "U", "kept:p", "kept:n"};
    start[kOldSession] = {"t", "p"};
    files.Start(start);
    MoveWrites writes;
    for (MoveStep step : MoveSteps(true)) {
      if (step == MoveStep::kOldRemoved) break;
      writes.Take(step);
      Apply(&files, step, ids, false);
    }
    files.mem[kReceiving].erase(ids.adopted);
    Check(!OldProfileMayLoseIt(files.mem[kReceiving].count(ids.adopted) > 0, false) && !OldProfileMayLoseIt(true, true) && OldProfileMayLoseIt(true, false),
          "the old Profile loses the Space only while the receiving one holds it and is not being deleted");
    Check(writes.Take(MoveStep::kKeptInOld), "a move may end with the Space kept in the old Profile");
    Apply(&files, MoveStep::kKeptInOld, ids, false);
    for (MoveStep step : SettleSteps(writes, false, false)) {
      writes.Take(step);
      Apply(&files, step, ids, false);
    }
    Check(!writes.JournalHeld() && files.mem[kLocal].empty() && files.mem[kIds].empty() && InOld(files.mem, ids, "t") && InOld(files.mem, ids, "p") && InOld(files.mem, ids, "n"),
          "the entry is cleared, the Hub ids go back and the old Profile has every page");
  }

  // Only what was copied leaves; a page made there since stays.
  const std::vector<MovePageSeen> old_pages = {{"a", "https://a/", "A"}, {"b", "https://b/", "B"}, {"c", "https://c/", "C"}, {"d", "https://d/", "D"}};
  const std::vector<MovePageSeen> there = {{"a", "https://elsewhere/", "x"}, {"y", "https://b/", "B"}, {"z", "https://c/", "another title"}};
  Check(PagesThatWent(std::vector<std::string>{"a", "c"}, old_pages, there) == std::set<std::string>({"a", "c"}), "with the entry's list, what is on it went");
  Check(PagesThatWent(std::nullopt, old_pages, there) == std::set<std::string>({"a", "b"}), "without one, only what the receiving Profile has, by identity or by address and title");
  g_rules.listed = false;
  Check(Walk(MoveSteps(true), Ids()).lost == 0, "an entry of an earlier build: nothing is lost at any crash point");
  g_rules = {};
  g_rules.keeps_uncopied = false;
  Check(Walk(MoveSteps(true), Ids()).lost > 0, "forgetting every pin of the Space loses one the move did not copy: the walk sees it");
  g_rules = {};

  // The sweep of a dead Space's tabs.
  Check(PinsKeptInLivingSpaces({{"p", "Home"}, {"q", "S"}, {"r", "gone"}}, {"Home", "U"}) == std::set<std::string>({"p"}),
        "a dead Space's tab does not forget the pin of its identity that lives in another Space");
  // The saved records are asked for that with no regard to the open tabs: the stale tab of the dead Space holds the identity of the pin that was re-homed.
  std::vector<RetainedPin> saved(1);
  saved[0].identity = "p";
  saved[0].space = "Home";
  const auto living = [&](const std::set<std::string>& held) {
    std::vector<std::pair<std::string, std::string>> pins;
    for (const RetainedPin& pin : WithCarriedPins({}, saved, held)) pins.emplace_back(pin.identity, pin.space);
    return PinsKeptInLivingSpaces(pins, {"Home", "U"});
  };
  Check(living({}).count("p") > 0 && living({"p"}).empty(), "a re-homed pin is seen while a stale tab holds its identity only when the open tabs are not left out");
  const base::DictValue copies = base::DictValue().Set("S", base::ListValue().Append("t"));
  Check(!DeadTabStays(copies, "S", "t") && DeadTabStays(copies, "S", "u") && !DeadTabStays(copies, "gone", "u"), "a dead Space's tab stays only when the move taken back did not copy its page");
  Check(DeadTabStays(copies, "gone", "f", /*favorite=*/true), "a Favorite made in a Space that was moved away stays: the move did not carry it");

  // The person opens a page and makes a pin in the receiving Profile while the move is still under way, and the browser stops before the mark: the start's take-back keeps both there.
  for (const Ids& ids : {Ids{"S", "S", ""}, Ids{"S", "S2", "S"}}) {
    const std::vector<MoveStep> moved = MoveSteps(true);
    const int after = IndexOf(moved, MoveStep::kReceivingSessionWritten);
    Check(Walk(moved, ids, -1, true, false, after).Clean(), "what was added in the receiving Profile during a move survives the take-back at a start");
    g_rules.listed = false;
    Check(Walk(moved, ids, -1, true, false, after).fresh > 0, "an entry of an earlier build does not say what was copied, and the take-back closes it: the walk sees it");
    g_rules = {};
  }

  // A start keeps the Space in the old Profile and cannot give its Hub ids back: the entry stays for the next one.
  Disk kept;
  kept[kLocal] = {"J", "final"};
  kept[kReceiving] = {"T"};
  kept[kOld] = {"S", "U", "kept:p", "kept:n"};
  kept[kOldSession] = {"t", "p"};
  kept[kIds] = {"at-receiving"};
  Repair(&kept, Ids(), {}, MoveStep::kHubIdsMoved);
  Check(!kept[kLocal].empty() && kept[kIds].count("at-receiving") > 0, "ids that are not read back as the old Profile's own keep the entry");
  Repair(&kept, Ids());
  Check(kept[kLocal].empty() && kept[kIds].empty() && InOld(kept, Ids(), "t") && InOld(kept, Ids(), "p"), "a later start gives them back and clears it");

  // The list in the journal.
  const MoveJournalEntry plain{"Default", "Profile 1", "a", "a"};
  MoveJournalEntry listed = plain;
  listed.copied = std::vector<std::string>{"x", "y"};
  Check(ParseMoveJournalEntry(base::Value(MoveJournalDict(listed))) == listed && !ParseMoveJournalEntry(base::Value(MoveJournalDict(plain)))->copied, "the list is written and read back; an entry without one has none");
  listed.copied->clear();
  Check(ParseMoveJournalEntry(base::Value(MoveJournalDict(listed))) == listed, "a move that copied no page has an empty list, which is not no list");
  base::DictValue typed = MoveJournalDict(plain);
  typed.Set("copied", "x");
  base::DictValue numbers = MoveJournalDict(plain);
  numbers.Set("copied", base::ListValue().Append(1));
  Check(!ParseMoveJournalEntry(base::Value(std::move(typed))) && !ParseMoveJournalEntry(base::Value(std::move(numbers))), "a list that is not one of texts leaves the entry alone");
}

// ---------------------------------------------------------------- the pages a move carries --

// The review's second finding: a pinned local file, an extension's page and a chrome:// page are pins the browser supports, and a move queued them for closure and carried none (it only looked
// at web pages). With the real rule for pin addresses (pin_state.h) every supported pin is carried, and one that cannot be stops the move before anything is closed.
void PagesInAMove() {
  const auto verdict = [](bool pinned, const char* address) {
    const GURL url(address);
    return PageInAMove(pinned, url.SchemeIsHTTPOrHTTPS(), IsSavablePinURL(url));
  };
  for (const char* address : {"https://example.com/a", "http://example.com/b", "file:///tmp/synthetic.pdf", "chrome-extension://abcdefghijklmnopabcdefghijklmnop/page.html", "chrome://extensions", "about:blank"}) {
    Check(verdict(true, address) == MovePage::kCarried, (std::string("a pinned ") + address + " is carried").c_str());
  }
  for (const char* address : {"data:text/plain,x", "javascript:void(0)", "blob:https://example.com/x", ""}) {
    Check(verdict(true, address) == MovePage::kStops, (std::string("a pinned '") + address + "' cannot be carried: the move stops").c_str());
  }
  Check(verdict(false, "https://example.com/a") == MovePage::kCarried, "a web page in Today is carried");
  for (const char* address : {"chrome://newtab/", "chrome://settings", "file:///tmp/x.html", "about:blank"}) {
    Check(verdict(false, address) == MovePage::kLeftBehind, (std::string("a Today page ") + address + " that is not a web page is left behind (as it always was), and never stops a move").c_str());
  }
}

// ---------------------------------------------------------------- what a purge leaves behind --

// The review's eighth finding: a store that cannot truncate its log (TRUNCATE_FAILED) left the old encrypted frames of a purged Profile in place, and the host dropped the Profile from its list
// as if the purge was complete. A purged Profile now stays on the list, marked, until both stores say they have truncated; a store stub that fails keeps it, one that succeeds drops it.
void APurgeWhoseLogsAreNotTruncated() {
  DeletedList list = {{kA, "Profile 2"}, {kB, "Profile 3"}};
  Check(!AnyPurgedWaiting(list), "nothing purged yet: nothing waits for a truncation");
  Check(MarkPurged(&list, {kA}) && list[0].purged && !list[1].purged && AnyPurgedWaiting(list) && !MarkPurged(&list, {kA}), "a purged Profile is marked on the list, once");
  // the store stub fails
  Check(!CleanUpPurged(&list, /*both_stores_truncated=*/false) && list.size() == 2 && AnyPurgedWaiting(list), "a store that cannot truncate (TRUNCATE_FAILED): the Profile stays on the list and is tried again");
  // and keeps failing, then works
  Check(!CleanUpPurged(&list, false) && list.size() == 2, "again: still on the list");
  Check(CleanUpPurged(&list, true) && list.size() == 1 && list[0].id == kB && !AnyPurgedWaiting(list), "both stores truncated: the purged Profile comes off, and only that one");
  // the mark survives a restart (the list is a file)
  DeletedList restart = {{kA, "Profile 2"}, {kB, "Profile 3"}};
  MarkPurged(&restart, {kB});
  const std::optional<DeletedList> back = ParseDeletedList(SerializeDeletedList(restart));
  Check(back && *back == restart && (*back)[1].purged && !(*back)[0].purged, "the mark is kept in the file, so a start still owes the truncation");
  Check(ParseDeletedList(std::string("{\"v\":1,\"profiles\":[{\"id\":\"") + kA + "\",\"folder\":\"Profile 2\"}]}")->at(0).purged == false, "a list written before the mark has none");
  // what a start does with the list: a purged Profile is not unmarked, forgotten or waited for
  const ReconcilePlan plan = PlanReconcile(restart, [](const DeletedProfile&) { return Existence::kGone; });
  Check(plan.forget.size() == 1 && plan.forget[0].id == kA && plan.unmark.empty() && plan.later.empty(), "a start leaves the purged Profile alone: nothing of it is left on the Hub to forget");
  // a Profile purged before it was marked, listed again
  DeletedList again = {{kA, "Profile 2", true}};
  Check(!AddDeleted(&again, {kA, "Profile 2"}) && again[0].purged, "adding it again does not unmark it");
  // The entry put on the list at the person's yes, before the deletion is certain, is only waiting: the snapshot does not cover it as gone (that would trash the Profile on the Hub before it is
  // deleted), it survives a restart in the file, a start that finds the Profile still there drops it, and the deletion becoming certain clears the wait.
  DeletedList early = {{kA, "Profile 2", false, /*waiting=*/true}, {kB, "Profile 3"}};
  Check(CoverableDeletedIds(early) == std::vector<std::string>{kB}, "a waiting entry is not covered as gone; a certain one is");
  early.push_back({"33333333-3333-4333-8333-333333333333", "Profile 4", /*purged=*/true});
  Check(CoverableDeletedIds(early) == std::vector<std::string>{kB}, "nor is a purged one");
  const std::optional<DeletedList> early_back = ParseDeletedList(SerializeDeletedList(early));
  Check(early_back && *early_back == early && (*early_back)[0].waiting, "the wait is kept in the file");
  const ReconcilePlan early_plan = PlanReconcile(early, [](const DeletedProfile&) { return Existence::kStillThere; });
  Check(early_plan.unmark.size() == 2 && early_plan.unmark[0].id == kA, "a start that finds a waiting entry's Profile still there takes it off (and unmarks it, which changes nothing)");
  Check(AddDeleted(&early, {kA, "Profile 2"}) && !early[0].waiting && CoverableDeletedIds(early) == std::vector<std::string>({kA, kB}), "the deletion becoming certain clears the wait: now it is covered");
  Check(!AddDeleted(&early, {kA, "Profile 2", false, true}) && !early[0].waiting, "a waiting entry never un-certain-ifies a certain one");
  // the step before a delete, and a send that was owed, when no window is open and phone sync is on
  const SendWithNoWindowRule rule = SendWithNoWindow();
  Check(rule.before_delete == BeforeDelete::kGoOnBehind && rule.owed_send_stays, "nothing to send from at the step before a delete: a send that failed (the person is told), and an owed send stays owed");
}

// ---------------------------------------------------------------- the second review's rules --

// Whether a purge's writes can lose the truncation of the stores' logs: after the record that tells the core a Profile is purged has been written nothing reports it again, so from there on
// either the marker is on disk or the logs have been truncated.
bool PurgeCanLoseTheTruncation(const std::vector<PurgeStep>& order) {
  bool marker = false, record = false, truncated = false;
  for (PurgeStep step : order) {
    switch (step) {
      case PurgeStep::kMarkerWritten: marker = true; break;
      case PurgeStep::kRecordWritten: record = true; break;
      case PurgeStep::kLogsTruncated: truncated = true; break;
      case PurgeStep::kMarkerCleared: if (truncated) marker = false; break;
    }
    if (record && !truncated && !marker) return true;  // a crash here: no marker, and the core reports nothing
  }
  return false;
}

void TheSecondReviewsRules() {
  using S = MoveStep;
  // The steps that end a move are the ones the move runs and the smoke walks.
  MoveWrites held;
  for (S step : {S::kJournalWritten, S::kJournalCommitted, S::kReceivingAdopted, S::kReceivingCommitted}) held.Take(step);
  Check(SettleSteps(held, false, false) == std::vector<S>({S::kReceivingUndone, S::kUndoCommitted, S::kJournalCleared, S::kClearCommitted}), "a move taken back while the receiving Profile holds the Space undoes it, commits, clears and commits");
  MoveWrites journal_only;
  journal_only.Take(S::kJournalWritten);
  Check(SettleSteps(journal_only, false, false) == std::vector<S>({S::kJournalCleared, S::kClearCommitted}) && SettleSteps(MoveWrites(), false, false).empty(), "one that only wrote its entry clears it; one that wrote nothing has nothing to settle");
  MoveWrites done;
  for (S step : MoveSteps(true)) {
    if (step == S::kJournalCleared) break;
    done.Take(step);
  }
  Check(SettleSteps(done, true, false) == std::vector<S>({S::kJournalCleared, S::kClearCommitted}) && SettleSteps(done, false, true).empty(), "a move that finished clears its entry; one whose loss could not be saved leaves it");
  Check(SettleSteps(MoveWrites::ForRepair(), true, false) == std::vector<S>({S::kJournalCleared, S::kClearCommitted}), "a start that has nothing to undo clears the entry");
  Check(RecoveryAfterUnheldCommit(S::kReceivingCommitted) == SettleSteps(held, false, false) && RecoveryAfterUnheldCommit(S::kJournalCommitted) == SettleSteps(journal_only, false, false),
        "what the smoke walks after a commit that did not hold is what the move's own settling runs (the same function)");

  // A Profile the record knows whose folder is gone from the disk and from the browser's list is a deleted one.
  const std::map<std::string, std::string> known = {{kA, "Default"}, {kB, "Profile 2"}};
  const auto gone = [](const std::string& folder) { return folder == "Profile 2"; };
  const std::set<std::string> seen = {kA, kB};  // seen present under this build
  const DeletedList lost = DeletedByAbsence({kA, kB}, known, seen, {}, gone);
  Check(lost.size() == 1 && lost[0].id == kB && lost[0].folder == "Profile 2", "a Profile the record knows whose folder is gone is found as deleted, whoever deleted it");
  Check(DeletedByAbsence({kA, kB}, known, seen, lost, gone).empty() && DeletedByAbsence({kB}, {}, seen, {}, gone).empty() && DeletedByAbsence({kA}, known, seen, {}, gone).empty(),
        "one already on the list, one whose folder the host never read, and one whose folder is still there are not");
  // What a start does, whether phone sync is on or not.
  const ReconcileStart off = WhatAStartDoes(/*list_loaded=*/true, /*folders_loaded=*/false, /*folders_loading=*/false);
  Check(off.settle_list && off.load_folders && off.try_again && !off.cover_lost, "phone sync off, the folders not read: the list is settled all the same, the folders are loaded, and what needs them waits");
  const ReconcileStart ready = WhatAStartDoes(true, true, false);
  Check(ready.settle_list && ready.cover_lost && !ready.load_folders && !ready.try_again, "folders read: Chromium's list and the record's Profiles are covered");
  Check(!WhatAStartDoes(true, false, true).load_folders && WhatAStartDoes(true, false, true).try_again, "folders being read: not read twice, tried again");

  // A purge's logs.
  Check(!PurgeCanLoseTheTruncation(PurgeWrites()), "the marker before the record: no crash point loses the truncation");
  Check(PurgeCanLoseTheTruncation({PurgeStep::kRecordWritten, PurgeStep::kMarkerWritten, PurgeStep::kLogsTruncated, PurgeStep::kMarkerCleared}) &&
            PurgeCanLoseTheTruncation({PurgeStep::kRecordWritten, PurgeStep::kLogsTruncated, PurgeStep::kMarkerWritten}),
        "the record before the marker (the first build): a crash between them loses it, and the model sees it");
  Check(TruncateLogsNow(true, false, false, true) && !TruncateLogsNow(false, false, false, true) && TruncateLogsNow(false, true, false, true) && !TruncateLogsNow(false, true, false, false) && TruncateLogsNow(false, false, true, false),
        "the logs are truncated once at every start, when a purged Profile waits (after a failure's wait), and whenever a purge removed one");
}


// ---------------------------------------------------------------- a Space that holds a saved page (snapshot) is not moved (the seventh review's decision) --

void SnapshotsAreNotMoved() {
  const std::string a(32, 'a'), b(32, 'b');
  const std::string viewer = "chrome://crescent-snapshot-viewer/";
  // Which pages show a snapshot: the viewer's address, with or without its live page; each once; nothing else.
  const std::string live = "?live=" + base::EscapeQueryParamValue("https://example.com/page", false);
  Check(SnapshotIdsShownBy({viewer + a, "https://example.com/", viewer + b + live, viewer + a, viewer + "not-an-id", "chrome://newtab/", "file:///tmp/x.html", ""}) == std::set<std::string>({a, b}),
        "a saved page's address names its file, with or without its live page; any other address names none; each id once");
  Check(SnapshotIdsShownBy({}).empty() && SnapshotIdsShownBy({"https://example.com/", "about:blank"}).empty(), "no saved page among the addresses: none counted");

  // The rule: a Space (or a Profile) that holds a saved page, or an imported page never opened, is not moved; one that holds none is.
  Check(MayMoveSpaces(0, 0) && !MayMoveSpaces(1, 0) && !MayMoveSpaces(2, 0), "no snapshot, no imported page never opened: the Spaces may be moved; a snapshot: they may not");
  Check(!MayMoveSpaces(0, 1) && !MayMoveSpaces(0, 5) && !MayMoveSpaces(1, 1), "an imported page never opened: they may not either (the move would retire its record and the receiving Profile would never have it)");
  // The dialog offers "Move to ..." only when the Spaces hold something and none of it is a saved page or an imported page never opened.
  Check(OffersToMoveSpaces(2, true, 0, 0), "the choice is offered for Spaces with content and nothing that cannot be carried");
  Check(!OffersToMoveSpaces(2, true, 1, 0) && !OffersToMoveSpaces(5, true, 3, 0), "a Profile that holds a snapshot is not offered to have its Spaces moved");
  Check(!OffersToMoveSpaces(2, true, 0, 1) && !OffersToMoveSpaces(5, true, 0, 4) && !OffersToMoveSpaces(2, true, 1, 1), "nor one that holds an imported page never opened");
  Check(!OffersToMoveSpaces(1, false, 0, 0) && OffersToMoveSpaces(1, true, 0, 0) && OffersToMoveSpaces(2, false, 0, 0), "(as before: an empty Home alone is not worth a question; more than one Space always is)");

  // What the person is told: our own words, the computer, never "Mac"; what to do instead.
  const std::u16string one = SpacesCannotMoveNote(1, 0, true), many = SpacesCannotMoveNote(3, 0, true);
  Check(Has(one, u"1 saved page (a snapshot)") && Has(many, u"3 saved pages (snapshots)"), "the dialog's note says how many saved pages hold the Spaces");
  Check(Has(one, u"Delete them with this Profile") && Has(one, u"cancel") && Has(one, u"remove them first") && !Has(one, u"imported"), "and that they are deleted with the Profile, or the person cancels and removes them first");
  const std::u16string menu_one = SpacesCannotMoveNote(1, 0, false), menu_many = SpacesCannotMoveNote(2, 0, false);
  Check(Has(menu_one, u"1 saved page (a snapshot)") && Has(menu_many, u"2 saved pages (snapshots)") && Has(menu_one, u"computer") && Has(menu_many, u"Remove them from the Space first") && Has(menu_one, u"Remove it from the Space first"),
        "the menu's note says it too, where the file is, and to remove them from the Space first");
  Check(!Has(one, u"Mac") && !Has(many, u"Mac") && !Has(menu_one, u"Mac") && !Has(menu_many, u"Mac") && !Has(menu_many, u"Delete them with this Profile"), "never 'Mac'; the menu does not talk of deleting a Profile");
  const std::u16string imp_one = SpacesCannotMoveNote(0, 1, true), imp_many = SpacesCannotMoveNote(0, 4, true), both = SpacesCannotMoveNote(2, 3, true);
  Check(Has(imp_one, u"1 imported page that was never opened can’t be moved") && Has(imp_many, u"4 imported pages that were never opened can’t be moved") && !Has(imp_one, u"saved page"), "the dialog's note names the imported pages that were never opened");
  Check(Has(imp_one, u"Delete them with this Profile") && Has(imp_one, u"cancel and open or remove them first") && Has(imp_many, u"cancel and open or remove them first"), "and that they are deleted with the Profile, or opened or removed first");
  Check(Has(both, u"2 saved pages (snapshots) and 3 imported pages that were never opened can’t be moved") && Has(both, u"Delete them with this Profile"), "both are named together when a Profile holds both");
  const std::u16string menu_imp = SpacesCannotMoveNote(0, 1, false), menu_imps = SpacesCannotMoveNote(0, 2, false), menu_both = SpacesCannotMoveNote(1, 2, false);
  Check(Has(menu_imp, u"1 imported page that was never opened") && Has(menu_imp, u"Open it in the Space, or remove it, first") && Has(menu_imps, u"Open them in the Space, or remove them, first") && !Has(menu_imp, u"computer"), "the menu's note for imported pages says to open or remove them");
  Check(Has(menu_both, u"1 saved page (a snapshot) and 2 imported pages that were never opened") && Has(menu_both, u"Remove the saved pages from the Space, and open or remove the imported pages, first") && !Has(menu_imp, u"Mac") && !Has(imp_one, u"Mac"), "and for both");

  // The sentence counts them (and says nothing of them when there are none); a snapshot taken meanwhile is a change of the counts, which the dialog's re-read at Confirm sees.
  ProfileCounts counts;
  counts.spaces = 2;
  counts.pins = 4;
  const std::u16string without = ConfirmationText(counts);
  counts.snapshots = 2;
  const std::u16string with = ConfirmationText(counts);
  Check(!Has(without, u"saved page") && Has(with, u"2 saved pages (snapshots)") && with != without, "the sentence counts the saved pages when there are some, and only then");
  counts.snapshots = 1;
  Check(Has(ConfirmationText(counts), u"1 saved page (snapshot)"), "one is one");
  ProfileCounts after_asking = counts;
  after_asking.snapshots = 2;
  Check(counts != after_asking && counts == ProfileCounts(counts), "a snapshot made while the dialog was open is a change of what it showed: the dialog is asked again");
  counts.snapshots = 0;
  const std::u16string no_imported = ConfirmationText(counts);
  counts.imported = 3;
  Check(!Has(no_imported, u"imported") && Has(ConfirmationText(counts), u"3 imported pages (never opened)") && !Has(ConfirmationText(counts), u"saved page"), "the sentence counts the imported pages never opened when there are some, and only then");
  counts.imported = 1;
  Check(Has(ConfirmationText(counts), u"1 imported page (never opened)"), "one is one");
  ProfileCounts imported_meanwhile = counts;
  imported_meanwhile.imported = 2;
  Check(counts != imported_meanwhile, "an import that arrived while the dialog was open is a change of what it showed: the dialog is asked again");
}

// ---------------------------------------------------------------- the imported pages never opened (the eighth review: R1) --

void ImportedPagesNeverOpened() {
  const auto node = [](const std::string& id, const std::string& space, const std::string& kind, const std::string& category, bool removed, bool materialized) {
    return base::DictValue().Set("id", id).Set("space_id", space).Set("kind", kind).Set("category", category).Set("removed", removed).Set("materialized", materialized);
  };
  base::ListValue nodes;
  nodes.Append(node("today-a", "A", "tab", "today", false, false));     // a Today page never opened
  nodes.Append(node("today-open", "A", "tab", "today", false, false));  // a Today page that is a tab now (its id is a live identity)
  nodes.Append(node("saved-done", "A", "tab", "saved", false, true));   // a pin that was made
  nodes.Append(node("saved-wait", "A", "tab", "saved", false, false));  // a pin an import recorded and the Space has not made
  nodes.Append(node("saved-gone", "A", "tab", "saved", true, false));   // removed by the person
  nodes.Append(node("bookmark-a", "A", "tab", "bookmark", false, false));
  nodes.Append(node("folder-a", "A", "folder", "saved", false, false));
  nodes.Append(node("fav-a", "A", "tab", "favorite", false, false));
  nodes.Append(node("today-b", "B", "tab", "today", false, false));
  nodes.Append(base::DictValue().Set("space_id", "A").Set("kind", "tab").Set("category", "today"));  // no id: not an import's node
  nodes.Append(base::Value("not a node"));
  const base::DictValue library = base::DictValue().Set("version", 1).Set("nodes", std::move(nodes));
  const std::set<std::string> live = {"today-open"};
  Check(UnopenedImportedPages(library, "A", live) == std::set<std::string>({"today-a", "saved-wait", "fav-a"}), "a Space's imported pages never opened: a Today page that is not a tab, a pin not made, a Favorite not made; not a page that is open, made, removed, a bookmark or a folder");
  Check(UnopenedImportedPages(library, "B", live) == std::set<std::string>({"today-b"}) && UnopenedImportedPages(library, "C", live).empty(), "by Space");
  Check(UnopenedImportedPages(library, "", live) == std::set<std::string>({"today-a", "saved-wait", "fav-a", "today-b"}), "and the Profile's, with no Space named");
  // A page whose Space is gone (a retained inert page of a deleted Space) is no Space's page: the Profile's count with the Spaces it has leaves it out.
  const std::set<std::string> spaces_left = {"A"};
  Check(UnopenedImportedPages(library, "", live, &spaces_left) == std::set<std::string>({"today-a", "saved-wait", "fav-a"}) &&
            UnopenedImportedPages(library, "B", live, &spaces_left) == std::set<std::string>({"today-b"}),
        "the Profile's count leaves out the pages of a Space that is gone (a named Space is asked as before)");
  Check(UnopenedImportedPages(library, "A", {}).count("today-open") == 1, "a Today page that is not a tab (its tab was closed) is one again");
  Check(UnopenedImportedPages(base::DictValue(), "A", live).empty() && UnopenedImportedPages(base::DictValue().Set("nodes", 5), "A", live).empty(), "no library, or one with no list of nodes: none");

  // The final check before a delete (R2): a saved page or an imported page that was not there when the person confirmed is something that arrived, whatever the Spaces and pins are.
  const Content confirmed{{"s1"}, {}, {"p1"}, {}, {}};
  Content now = confirmed;
  Check(!ContentArrived(confirmed, now), "nothing arrived");
  now.snapshots = {std::string(32, 'a')};
  Check(ContentArrived(confirmed, now), "a saved page's viewer opened in a popup or a Today tab during the send arrived: the delete is called off");
  Content with_one = confirmed;
  with_one.snapshots = {std::string(32, 'a')};
  Check(!ContentArrived(with_one, with_one) && !ContentArrived(with_one, confirmed), "one the person was told about, and one that is gone, are not arrivals");
  Content replaced = with_one;
  replaced.snapshots = {std::string(32, 'b')};
  Check(ContentArrived(with_one, replaced), "one saved page replaced by another is an arrival (by identity, not by count)");
  Content grown = with_one;
  grown.snapshots.insert(std::string(32, 'c'));
  Check(ContentArrived(with_one, grown), "one more is an arrival");
  now = confirmed;
  now.imported = {"today-a"};
  Check(ContentArrived(confirmed, now), "an imported page never opened that arrived (an import during the send) is an arrival");
  Content with_import = confirmed;
  with_import.imported = {"today-a"};
  Content more_imports = with_import;
  more_imports.imported.insert("today-b");
  Check(!ContentArrived(with_import, with_import) && ContentArrived(with_import, more_imports), "the ones the person was told about are not, one more is");
  Check(LeftAfterEveryMove(Content{{"home"}, {}, {}, {std::string(32, 'a')}, {}}, std::nullopt) && LeftAfterEveryMove(Content{{"home"}, {}, {}, {}, {"today-a"}}, std::nullopt) && !LeftAfterEveryMove(Content{{"home"}, {}, {}, {}, {}}, std::nullopt),
        "after every Space moved, a saved page or an imported page never opened that is left is something that stayed (a move leaves none)");

  // S1: the pages open in the Profile are part of what the person confirmed. A Today page opened in another window during the send is something that arrived, whatever the pins are.
  {
    const Content before{{"s1"}, {}, {"p1"}, {}, {}, {"t-pin", "t-today"}};
    Content during = before;
    Check(!ContentArrived(before, during), "the same pages open: nothing arrived");
    during.tabs.insert("t-new-today");
    Check(ContentArrived(before, during), "a Today page opened in another window while the send waited arrived: the delete is called off (the count of tabs 1 to 2 is not a thing the person confirmed)");
    during = before;
    during.pins.insert("p2");
    during.tabs.insert("t-new-pin");
    Check(ContentArrived(before, during), "so does a pin made meanwhile");
    during = before;
    during.tabs.erase("t-today");
    Check(!ContentArrived(before, during), "a page closed meanwhile is not an arrival: nothing the person has not seen");
    during = before;
    during.tabs.erase("t-today");
    during.tabs.insert("t-other");
    Check(ContentArrived(before, during), "a page closed and another opened is one that arrived (by identity, not by count)");
    Check(LeftAfterEveryMove(Content{{"home"}, {}, {}, {}, {}, {"t-new"}, {"t-new"}}, std::nullopt) && !LeftAfterEveryMove(Content{{"home"}, {}, {}, {}, {}, {}, {}}, std::nullopt), "after every Space moved, an open page of a Space that is left (opened during the wait) is something that stayed");
    Check(!LeftAfterEveryMove(Content{{"home"}, {}, {}, {}, {}, {"t-popup"}, {}}, std::nullopt), "a popup's page is in no Space: a move leaves it, and it is not something that stayed (a new one is an arrival, below)");
  }

  // T1: the pages open in the Profile are every window's, whatever its kind: a popup and an app window are windows of the Profile, and a page opened there during the send is an arrival.
  {
    OpenWindowFacts normal{WindowKind::kNormal, {{"t-normal", false, false}, {"t-favorite", true, false}, {"t-newtab", false, true}}};
    OpenWindowFacts popup{WindowKind::kPopup, {{"t-popup", false, false}}};
    OpenWindowFacts app{WindowKind::kApp, {{"t-app", false, false}, {"", false, false}}};
    OpenWindowFacts other{WindowKind::kOther, {{"t-other", false, false}}};
    Check(OpenPageIdentities({normal}, WindowsCounted::kAll) == std::set<std::string>({"t-normal"}), "a Favorite and a page that shows nothing are not among the open pages");
    Check(OpenPageIdentities({normal, popup, app, other}, WindowsCounted::kNormalOnly) == std::set<std::string>({"t-normal"}), "the pages of Spaces are the normal windows'");
    Check(OpenPageIdentities({normal, popup, app, other}, WindowsCounted::kAll) == std::set<std::string>({"t-normal", "t-popup", "t-app", "t-other"}), "a popup's, an app window's and any other window's pages are among them, and a page with no identity is not");
    const Content seen_then{{"s1"}, {}, {}, {}, {}, OpenPageIdentities({normal}, WindowsCounted::kAll)};
    Content seen_now = seen_then;
    seen_now.tabs = OpenPageIdentities({normal, popup}, WindowsCounted::kAll);
    Check(ContentArrived(seen_then, seen_now), "a page opened in a popup of the Profile during the send arrived: the delete is called off");
    seen_now.tabs = OpenPageIdentities({normal, app}, WindowsCounted::kAll);
    Check(ContentArrived(seen_then, seen_now), "so does one opened in an app window");
    seen_now.tabs = OpenPageIdentities({normal}, WindowsCounted::kAll);
    Check(!ContentArrived(seen_then, seen_now), "and a window that shows what it showed does not");
  }

  // T2: at the start of a move, before anything is closed, a page that was not confirmed stops it; the pins the Profile keeps are the confirmed pins and come into the move's window.
  {
    const Content told{{"s1"}, {}, {"p1", "p2"}, {}, {}, {"t-today"}};
    Check(!PagesArrivedBeforeMove(told, {"t-today"}) && !PagesArrivedBeforeMove(told, {}), "nothing opened: the move goes on, and one that has closed pages is fine");
    Check(!PagesArrivedBeforeMove(told, {"t-today", "p1", "p2"}), "the pins the Profile keeps, opened in the window the move uses, are the confirmed pins, not new pages");
    Check(PagesArrivedBeforeMove(told, {"t-today", "t-local-pdf"}), "a page opened after the person confirmed (a local PDF, which a move would close and not carry) stops the move");
    Check(PagesArrivedBeforeMove(told, {"p3"}), "so does a pin that was not confirmed");
    Check(!PagesArrivedBeforeMove(Content{{"s1"}, {}, {}, {}, {}, {"t-popup"}, {}}, {"t-popup"}) && PagesArrivedBeforeMove(Content{{"s1"}, {}, {}, {}, {}, {"t-popup"}, {}}, {"t-popup", "t-popup-new"}), "after the moves: a popup that was open when the person confirmed is not an arrival, one opened since is");
    const std::u16string stop_note = PageArrivedBeforeMoveNote();
    Check(Has(stop_note, u"opened in the Profile after you confirmed") && Has(stop_note, u"nothing was deleted") && Has(stop_note, u"not web pages") && Has(stop_note, u"close with it") && !Has(stop_note, u"Mac"), "the note says nothing was deleted, and that pages that are not web pages are not carried");
  }

  // T3: after every move the Profile may have one empty Space, the one the move left; a Space made meanwhile that made_meanwhile it is something that stayed.
  {
    const Content kept_home{{"h"}, {}, {}, {}, {}, {}};
    const Content made_meanwhile{{"n"}, {}, {}, {}, {}, {}};
    Check(!LeftAfterEveryMove(kept_home, std::nullopt) && !LeftAfterEveryMove(made_meanwhile, std::nullopt), "right after the last move any single empty Space is the one the Profile kept");
    Check(!LeftAfterEveryMove(kept_home, std::string("h")), "later, the Space the move left is still the only one");
    Check(LeftAfterEveryMove(made_meanwhile, std::string("h")), "a Space made meanwhile in place of it is something that stayed: it is not deleted unseen");
    Check(LeftAfterEveryMove(Content{{"h", "n"}, {}, {}, {}, {}, {}}, std::string("h")) && LeftAfterEveryMove(Content{{}, {}, {}, {}, {}, {}}, std::string("h")), "nor is a second Space, nor none");
  }
}

// ---------------------------------------------------------------- what a rollback keeps and what it takes back (the eighth review: R3, R4, R5) --

void RollbackKeepsWhatIsTheirs() {
  // R4: what the move added is closed and forgotten, what is left is kept: the two are a partition of what is in the Space.
  const std::set<std::string> moved = {"p1", "p2", "t1"};
  const std::vector<std::string> identities = {"p1", "made-meanwhile", "t1", "", "p2", "another"};
  const std::vector<size_t> added = TabsAddedByAMove(identities, moved), left = TabsLeftByAMove(identities, moved);
  Check(added == std::vector<size_t>({0, 2, 4}) && left == std::vector<size_t>({1, 3, 5}), "the tabs a move added are closed; a tab with another identity, or none, is the person's and is kept");
  std::set<size_t> all(added.begin(), added.end());
  all.insert(left.begin(), left.end());
  Check(all.size() == identities.size() && added.size() + left.size() == identities.size(), "closed and kept are a partition of the Space's tabs: none is both, none is neither");
  const std::vector<std::string> kept = {"p1", "made-meanwhile", "p2"};
  Check(PinsToForgetOnTakeBack(kept, moved) == std::vector<std::string>({"p1", "p2"}) && PinsLeftByAMove(kept, moved) == std::vector<std::string>({"made-meanwhile"}), "the same for the pins the Profile keeps");
  Check(TabsLeftByAMove({"x", "y"}, {}).size() == 2 && TabsLeftByAMove({}, moved).empty() && PinsLeftByAMove({"x"}, {}).size() == 1, "a move that carried nothing leaves everything; an empty Space leaves nothing");

  // R3: a Profile whose only Space is the adopted one (a new Profile). Home is made FIRST, so that there is a Space to keep the person's pins in; only then is the adopted Space removed.
  {
    base::DictValue registry;
    base::DictValue folders;
    const std::string adopted = base::Uuid::GenerateRandomV4().AsLowercaseString();
    registry.Set("version", 1);
    base::ListValue spaces;
    spaces.Append(base::DictValue().Set("id", adopted).Set("name", "Reading"));
    registry.Set("spaces", std::move(spaces));
    const auto ids_of = [](const base::DictValue& r) {
      std::vector<std::string> ids;
      for (const base::Value& value : *r.FindList("spaces")) ids.push_back(*value.GetDict().FindString("id"));
      return ids;
    };
    Check(SpaceToRehomeInto(ids_of(registry), adopted).empty(), "with the adopted Space the only one there is nowhere to keep the person's pins yet");
    const std::optional<std::string> home = CreateSpace(registry, u"Home");
    Check(home && SpaceToRehomeInto(ids_of(registry), adopted) == *home, "once Home is made first it is where they go");
    Check(RemoveSpace(registry, folders, adopted) && ids_of(registry) == std::vector<std::string>({*home}), "and the adopted Space is then removed without making another Home: the Profile has the one it kept the pins in");
    const std::vector<std::string> dead = DeadSpacesAfterRollback({}, adopted);
    Check(IsDeadSpace(dead, adopted) && !IsDeadSpace(dead, *home) && TabsOfDeadSpaces(dead, {*home}, {*home, adopted, *home}) == std::vector<size_t>({1}),
          "the adopted id is dead only now: what was kept in Home is not swept, what the session brings back under the dead id is");
  }

  // R5: the journal's entry is read typed: a field that is there and is not text is an error, never "absent". An `adopted` that is a number must not be taken for the old Space's id.
  {
    const std::string source = "\"source\":\"Default\",\"target\":\"Profile 2\",\"space\":\"11111111-1111-4111-8111-111111111111\"";
    const auto parse = [](const std::string& text) {
      const std::optional<base::Value> value = base::JSONReader::Read(text, base::JSON_PARSE_RFC);
      return value ? ParseMoveJournalEntry(*value) : std::nullopt;
    };
    const std::optional<MoveJournalEntry> full = parse("{" + source + ",\"adopted\":\"22222222-2222-4222-8222-222222222222\",\"binding\":\"{\\\"hubs\\\":1}\"}");
    Check(full && full->adopted == "22222222-2222-4222-8222-222222222222" && full->binding == "{\"hubs\":1}" && full->source == "Default" && full->target == "Profile 2", "an entry as it was written is read whole");
    const std::optional<MoveJournalEntry> legacy = parse("{" + source + "}");
    Check(legacy && legacy->adopted == legacy->space && legacy->binding.empty(), "an entry of an earlier build has no adopted id: it holds the Space under the one id");
    Check(!parse("{" + source + ",\"adopted\":5}") && !parse("{" + source + ",\"adopted\":null}") && !parse("{" + source + ",\"adopted\":[\"x\"]}") && !parse("{" + source + ",\"adopted\":{}}"),
          "an `adopted` that is there and is not text is an unreadable entry (not the old id: a repair would take out a Space the receiving Profile had)");
    Check(!parse("{" + source + ",\"adopted\":\"22222222-2222-4222-8222-222222222222\",\"binding\":5}") && !parse("{" + source + ",\"binding\":[]}"), "a binding that is not text is unreadable too");
    Check(parse("{" + source + ",\"adopted\":\"22222222-2222-4222-8222-222222222222\",\"snapshots\":[\"" + std::string(32, 'c') + "\",5]}") && parse("{" + source + ",\"snapshots\":5}"), "a list of snapshot files an earlier build wrote is read past, whatever it holds");
    Check(!parse("{\"source\":\"Default\",\"target\":\"Profile 2\"}") && !parse("{\"source\":5,\"target\":\"Profile 2\",\"space\":\"x\"}") && !parse("{\"source\":\"Default\",\"target\":\"Profile 2\",\"space\":7}") && !parse("[1]") && !parse("\"text\""), "no Space, a folder or Space that is not text, or an entry that is not an object: unreadable");
    Check(!parse("{\"source\":\"Default\",\"target\":\"Default\",\"space\":\"x\"}") && !parse("{\"source\":\"../x\",\"target\":\"Profile 2\",\"space\":\"x\"}") && !parse("{\"source\":\"Default\",\"target\":\"Profile 2\",\"space\":\"\"}"), "and one that names the same Profile twice, a path, or no Space is not an entry to act on");
  }

  // S2: the kept pins a rollback re-homes are the ones the move did not add, in the Space it removes.
  {
    const std::set<std::string> carried = {"p1", "p2"};
    Check(RehomeKeptPin("mine", "a", "a", carried) && !RehomeKeptPin("p1", "a", "a", carried) && !RehomeKeptPin("mine", "b", "a", carried) && !RehomeKeptPin("mine", "a", "b", carried), "a kept pin is re-homed when it is in the removed Space and the move did not add it");
    Check(RehomeKeptPin("p9", "a", "a", {}) && !RehomeKeptPin("", "b", "a", {}), "a move that carried nothing re-homes all of the Space's pins, and only its pins");
    // A moved copy whose close is waiting (its page asked whether to leave and the person said Stay) is in the Space still: the tabs the rollback re-homes leave it out.
    Check(TabsLeftByAMove({"p1", "mine", "p2"}, carried) == std::vector<size_t>({1}), "of the tabs still in the Space after the close was asked for, only the person's is re-homed: the copies of the move that stayed are not");
  }

  // S3: the verification of a journal write and the start's reading are one reading of an entry: a missing `adopted` means the Space's own id in both.
  {
    const std::string space = "11111111-1111-4111-8111-111111111111", adopted = "22222222-2222-4222-8222-222222222222";
    const std::string src = "\"source\":\"Default\",\"target\":\"Profile 2\",\"space\":\"" + space + "\"";
    const MoveJournalEntry legacy{"Default", "Profile 2", space, space, ""};
    const MoveJournalEntry full{"Default", "Profile 2", space, adopted, "{\"hubs\":1}"};
    const MoveJournalEntry other{"Default", "Profile 2", space, adopted, ""};
    const auto has = [&](const std::string& element, const MoveJournalEntry& entry) { return LocalStateHasEntry("{\"crescent\":{\"pending_space_moves\":[" + element + "]}}", entry); };
    Check(has("{" + src + "}", legacy) && !has("{" + src + "}", other), "an entry of an earlier build (no `adopted`) is verified as the Space under its own id: a failed clear write is not reported as cleared");
    const std::vector<std::string> elements = {"{" + src + "}", "{" + src + ",\"adopted\":\"" + adopted + "\"}", "{" + src + ",\"adopted\":\"" + adopted + "\",\"binding\":\"{\\\"hubs\\\":1}\"}", "{" + src + ",\"adopted\":5}",
                                               "{" + src + ",\"binding\":7}", "{" + src + ",\"adopted\":\"" + adopted + "\",\"snapshots\":[\"x\"]}", "{\"source\":\"Default\",\"target\":\"Default\",\"space\":\"" + space + "\"}", "5"};
    int disagreements = 0;
    for (const std::string& element : elements) {
      const std::optional<base::Value> value = base::JSONReader::Read(element, base::JSON_PARSE_RFC);
      const std::optional<MoveJournalEntry> parsed = value ? ParseMoveJournalEntry(*value) : std::nullopt;
      for (const MoveJournalEntry& candidate : {legacy, full, other}) {
        if (has(element, candidate) != (parsed && *parsed == candidate)) ++disagreements;
      }
    }
    Check(disagreements == 0, "for every entry the verification finds exactly what the parser reads: the two cannot disagree on a legacy entry, a field of the wrong type, or an unknown field");
  }

  // S4: the words for a pinned page that cannot be carried (the check before a Profile is made says them, as the capture's stop does).
  {
    const std::u16string note = UncarriablePinNote();
    Check(Has(note, u"pinned page") && Has(note, u"stays where it is") && !Has(note, u"Mac") && !Has(note, u"saved page"), "the note for a pinned page that cannot be carried is our own words");
  }
}

// ---------------------------------------------------------------- the fourth review's rules --

void TheFourthReviewsRules() {
  // H1: only a Profile seen present under this build can be taken as deleted by its absence; a file of an earlier build has none seen.
  const std::string legacy_file = std::string("{\"profiles\":{\"") + kA + "\":\"Default\",\"" + kB + "\":\"Profile 2\"}}";
  const KnownProfiles legacy = ParseKnownProfiles(legacy_file);
  Check(legacy.folders.size() == 2 && legacy.present.empty(), "a profiles.json of an earlier build has the folders and none seen present");
  const std::map<std::string, std::string> known = legacy.folders;
  std::set<std::string> present = legacy.present;
  const auto folder_exists = [](const std::string& folder) { return folder == "Default"; };  // the first start under this build: Profile 2's folder is gone (deleted before it shipped)
  Check(NoteProfilesPresent(&present, known, folder_exists) && present == std::set<std::string>({kA}), "the first start notes the Profiles whose folder exists, and only those");
  Check(!NoteProfilesPresent(&present, known, folder_exists), "noting again changes nothing");
  const auto gone = [](const std::string& folder) { return folder == "Profile 2"; };
  Check(DeletedByAbsence({kA, kB}, known, present, {}, gone).empty(), "a Profile the record shows live whose folder was gone when this build first ran is left alone (publish on the old build, sync off, delete, upgrade)");
  // A Profile seen present under this build and then gone is taken.
  std::set<std::string> both;
  NoteProfilesPresent(&both, known, [](const std::string&) { return true; });
  const DeletedList taken = DeletedByAbsence({kA, kB}, known, both, {}, gone);
  Check(both == std::set<std::string>({kA, kB}) && taken.size() == 1 && taken[0].id == kB, "one seen present under this build and gone at a later start is found as deleted");
  // The file as text.
  KnownProfiles kept{known, both};
  const KnownProfiles round = ParseKnownProfiles(SerializeKnownProfiles(kept));
  Check(round == kept, "the file round-trips with the ids seen present");
  Check(ParseKnownProfiles("").folders.empty() && ParseKnownProfiles("not json").present.empty() && ParseKnownProfiles("[1]").folders.empty(), "text that is not the file is none seen, none known");
  Check(ParseKnownProfiles(std::string("{\"profiles\":{},\"present\":[\"nope\",5,\"") + kA + "\"]}").present == std::set<std::string>({kA}), "an entry that is not a Profile id is not read");
  std::set<std::string> odd;
  NoteProfilesPresent(&odd, {{"not-an-id", "Default"}, {kA, "../Default"}, {kB, "Profile 2"}}, [](const std::string&) { return true; });
  Check(odd == std::set<std::string>({kB}), "only a Profile id with a plain folder name is noted");

  // H2b: the dead list.
  std::vector<std::string> dead;
  dead = DeadSpacesAfterRollback(dead, "s1");
  dead = DeadSpacesAfterRollback(dead, "s2");
  dead = DeadSpacesAfterRollback(dead, "s1");
  Check(dead == std::vector<std::string>({"s2", "s1"}) && IsDeadSpace(dead, "s1") && !IsDeadSpace(dead, "s3") && !IsDeadSpace(dead, ""), "a rolled-back Space's id is on the list once, last");
  Check(DeadSpacesAfterRollback(dead, "") == dead, "an empty id changes nothing");
  Check(DeadSpacesAfterAdoption(dead, "s2") == std::vector<std::string>({"s1"}) && DeadSpacesAfterAdoption(dead, "zz") == dead, "a Space adopted again under that id is not dead any more");
  std::vector<std::string> many;
  for (size_t i = 0; i < 200; ++i) many = DeadSpacesAfterRollback(many, "d" + std::to_string(i));
  Check(many.size() == 200 && IsDeadSpace(many, "d0") && IsDeadSpace(many, "d199"), "no id is ever dropped: after 200 rollbacks the oldest Space is still dead (a tab restored from it is still closed)");

  // H3: what a forced session write means.
  Check(SessionWriteHeld(true, false), "the backend answered and reported no error, nothing waits for the encryptor: on disk");
  Check(!SessionWriteHeld(true, true), "the backend answered with no error while an encrypted append waits in memory for the key: not on disk");
  Check(!SessionWriteHeld(false, false) && !SessionWriteHeld(false, true), "a write error is not on disk");

  // A receiving Profile that waits for "Restore pages?" after a crash does not save its session: the move does not start, and says so.
  Check(SessionWaitsForCrashAnswer(true, true, false), "a loaded Profile whose session service is not saving is waiting for the crash to be answered: the move does not start");
  Check(!SessionWaitsForCrashAnswer(true, true, true), "a session that saves lets the move start");
  Check(!SessionWaitsForCrashAnswer(false, true, false) && !SessionWaitsForCrashAnswer(false, false, false), "a Profile that is not loaded has nothing to ask yet (it is asked again once it has loaded)");
  Check(!SessionWaitsForCrashAnswer(true, false, false), "a Profile without a session service is not a crash waiting for an answer (the write fails for its own reason: SessionWriteHeld)");
  Check(RestorePagesFirstNote() == u"Restore or close “Restore pages?” first, then move the Space.", "the note names Chromium's bubble and what to do");
  Check(NoteForFailedSessionWrite(false, true) == RestorePagesFirstNote(), "a session write that failed because the crash is not answered says so, not nothing");
  Check(!NoteForFailedSessionWrite(false, false) && !NoteForFailedSessionWrite(true, true) && !NoteForFailedSessionWrite(true, false), "any other failure, and a write that held, say nothing");
  Check(EmojiToGiveBack("🌙", "🌙") && !EmojiToGiveBack("", "") && !EmojiToGiveBack("🌙", ""), "the emoji a move lent the Profile is given back when it is still the one it set");
  Check(!EmojiToGiveBack("🔥", "🌙") && !EmojiToGiveBack("", "🌙"), "an emoji the person chose since (or cleared) is theirs and stays");
  Check(GiveEmojiBackWhenMoveEnds(false, false, false, true), "a move taken back gives the lent emoji back");
  Check(!GiveEmojiBackWhenMoveEnds(false, true, false, true) && !GiveEmojiBackWhenMoveEnds(false, false, true, true),
        "a move the next start finishes, or whose old Profile has lost the Space, keeps the emoji with the Space");
  Check(!GiveEmojiBackWhenMoveEnds(true, false, false, true) && !GiveEmojiBackWhenMoveEnds(false, false, false, false), "a move made, or one that lent nothing, gives nothing back");
  Check(RefuseMoveForCrashAnswer(true, true) && !RefuseMoveForCrashAnswer(true, false) && !RefuseMoveForCrashAnswer(false, true),
        "refused up front only where the bubble is: a waiting Profile with a window");

  // M2: a Profile Chromium has marked for deletion takes no Space either.
  InProgress none;
  Check(MayReceiveSpaces("Profile 2", none, false) && !MayReceiveSpaces("Profile 2", none, true), "a Profile marked for deletion takes none, whoever began its deletion");
  none.Begin("Profile 2");
  Check(!MayReceiveSpaces("Profile 2", none, false), "nor one whose deletion is in progress (the dialog's, or a policy's taken when Chromium scheduled it)");

  // H4: a retained pin is carried whole (every field the Profile stores of it).
  RetainedPin retained;
  retained.identity = "p1";
  retained.space = "s";
  retained.folder = "f1";
  retained.url = "https://example.com/a";
  retained.title = "Stored";
  retained.name = u"Mine";
  retained.emoji = u"\U0001F4C4";
  retained.added_ms = 1'700'000'000'000;
  retained.split = "split-1";
  retained.snooze_until_ms = 1'900'000'000'000;
  const PinRecord record = RetainedPinRecord(retained, 3);
  Check(record.identity == "p1" && record.address == "https://example.com/a" && record.title == "Stored" && record.folder == "f1" && record.name == u"Mine" && record.emoji == u"\U0001F4C4" &&
            record.added_ms == 1'700'000'000'000 && record.snooze_until_ms == 1'900'000'000'000 && record.pinned && record.position == 3 && !record.title_is_pages_own,
        "a retained pin as the move gives it carries its address, title, folder, name, emoji, added time and snooze");
  RetainedPin plain = retained;
  plain.emoji.clear();
  plain.added_ms = 0;
  Check(PinFingerprint(RetainedPinRecord(plain, 3)) != PinFingerprint(record), "the emoji and the added time of a retained pin are in what is compared (the old projection dropped both, so a decorated pin and a plain one looked the same)");
}

// ---------------------------------------------------------------- the fifth review's rules --

void TheFifthReviewsRules() {
  // F2: which tabs a sweep closes has no notion of time: a window restored a minute or a day after the rollback is swept as it is restored, and a Space the registry has again is not dead.
  const std::vector<std::string> dead = {"dead-1", "dead-2"};
  const std::set<std::string> registry = {"home", "dead-2"};  // (dead-2 was adopted again)
  Check(TabsOfDeadSpaces(dead, registry, {"home", "dead-1", "dead-2", "dead-1", ""}) == std::vector<size_t>({1, 3}), "the tabs of a dead Space are closed; those of a Space the registry has again, of Home, and with no Space are not");
  Check(TabsOfDeadSpaces(dead, registry, {"dead-1"}) == std::vector<size_t>({0}) && TabsOfDeadSpaces(dead, registry, {"dead-1"}) == TabsOfDeadSpaces(dead, registry, {"dead-1"}),
        "a window restored long after the rollback: the same answer, whenever it is asked");
  Check(TabsOfDeadSpaces({}, registry, {"dead-1"}).empty() && TabsOfDeadSpaces(dead, registry, {}).empty(), "no dead Space, or no tab: nothing to close");

  // (d): the journal entry is verified whole, and a file that cannot be read says nothing.
  const MoveJournalEntry entry{"Default", "Profile 2", "11111111-1111-4111-8111-111111111111", "22222222-2222-4222-8222-222222222222", "{\"hubs\":1}"};
  const std::string written = std::string("{\"crescent\":{\"pending_space_moves\":[{\"source\":\"Default\",\"target\":\"Profile 2\",\"space\":\"11111111-1111-4111-8111-111111111111\",\"adopted\":\"22222222-2222-4222-8222-222222222222\","
                                          "\"binding\":\"{\\\"hubs\\\":1}\"}]}}");
  Check(LocalStateHasEntry(written, entry), "the entry as it was written is found");
  MoveJournalEntry other_binding = entry;
  other_binding.binding = "{\"hubs\":2}";
  MoveJournalEntry none = entry;
  none.binding.clear();
  Check(!LocalStateHasEntry(written, other_binding) && !LocalStateHasEntry(written, none), "the same folders and ids with another Hub binding is not this entry (a start acts on it)");
  Check(IsJsonObjectText("{}") && IsJsonObjectText(written) && !IsJsonObjectText("") && !IsJsonObjectText("{\"a\":") && !IsJsonObjectText("[1]") && !IsJsonObjectText("not json"),
        "a file is readable when it is a JSON object: any other text is unreadable, not 'without the entry'");
  // (10) The journal's text fields are typed: a "binding" that is not text is an error and the entry is not this one; an entry an earlier build wrote with snapshot files is read and the files are
  // ignored (no snapshot is carried any more; nothing in a start acts on them).
  {
    const std::string prefix = "{\"crescent\":{\"pending_space_moves\":[{\"source\":\"Default\",\"target\":\"Profile 2\",\"space\":\"11111111-1111-4111-8111-111111111111\",\"adopted\":\"22222222-2222-4222-8222-222222222222\"";
    const MoveJournalEntry no_binding{"Default", "Profile 2", "11111111-1111-4111-8111-111111111111", "22222222-2222-4222-8222-222222222222", ""};
    Check(LocalStateHasEntry(prefix + "}]}}", no_binding) && !LocalStateHasEntry(prefix + "}]}}", entry), "an entry with no binding is the entry with none");
    Check(!LocalStateHasEntry(prefix + ",\"binding\":5}]}}", no_binding) && !LocalStateHasEntry(prefix + ",\"binding\":null}]}}", no_binding) && !LocalStateHasEntry(prefix + ",\"binding\":[\"x\"]}]}}", no_binding),
          "a binding that is not text is an error: the entry is not found, and is not an entry with no binding");
    const std::string old_snapshot(32, 'c');
    Check(LocalStateHasEntry(prefix + ",\"binding\":\"{\\\"hubs\\\":1}\",\"snapshots\":[\"" + old_snapshot + "\"]}]}}", entry) && LocalStateHasEntry(prefix + ",\"snapshots\":[\"" + old_snapshot + "\",5]}]}}", no_binding) &&
              LocalStateHasEntry(prefix + ",\"snapshots\":5}]}}", no_binding),
          "an entry of an earlier build that names snapshot files is read: its ids and Hub ids decide, the files are ignored (whatever they are)");
  }
  // (11) What a rollback leaves in the Space it removes is kept: it goes to the receiving Profile's first other Space (its Home), and is not closed.
  {
    Check(SpaceToRehomeInto({"home", "a", "b"}, "a") == "home" && SpaceToRehomeInto({"a", "home", "b"}, "a") == "home" && SpaceToRehomeInto({"home", "b", "a"}, "a") == "home", "the first Space that is not the one removed, wherever the removed one is");
    Check(SpaceToRehomeInto({"a"}, "a").empty() && SpaceToRehomeInto({}, "a").empty() && SpaceToRehomeInto({"a", "a"}, "a").empty(), "none when the removed Space is the only one");
    // After the re-home the sweep sees only what session restore brings back with a dead id.
    const std::vector<std::string> removed = {"a"};
    const std::set<std::string> kept_spaces = {"home"};
    Check(TabsOfDeadSpaces(removed, kept_spaces, {"home", "home"}).empty() && TabsOfDeadSpaces(removed, kept_spaces, {"home", "a"}) == std::vector<size_t>({1}), "a tab the rollback re-homed is Home's and is not swept; one restored with the dead id is");
  }
  // (8) A move taken back gives up only what it added.
  {
    const std::set<std::string> moved = {"p1", "p2", "t1"};
    Check(TabsAddedByAMove({"p1", "mine-made-meanwhile", "t1", "", "p2"}, moved) == std::vector<size_t>({0, 2, 4}), "the tabs of the Space the move added are the ones whose identity it carried: a pin the person made meanwhile is not");
    Check(PinsToForgetOnTakeBack({"p1", "mine-made-meanwhile", "p2"}, moved) == std::vector<std::string>({"p1", "p2"}), "nor is a kept pin the person made in the Space while the move waited forgotten");
    Check(TabsAddedByAMove({}, moved).empty() && PinsToForgetOnTakeBack({"x"}, {}).empty(), "nothing in the Space, or nothing carried: nothing to give up");
  }
}

// ---------------------------------------------------------------- deletions in progress --

void ProfilesBeingDeleted() {
  // Two dialogs on the last two Profiles: the second does not pass once the first is confirmed.
  std::vector<ProfileFacts> two = {{"Default"}, {"Profile 2"}};
  InProgress deleting;
  Check(ProfilesThatCount(two, deleting) == 2 && CanDeleteProfile(ProfilesThatCount(two, deleting)), "two Profiles: either can be deleted");
  Check(deleting.Begin("Default"), "the first deletion is confirmed");
  Check(ProfilesThatCount(two, deleting) == 1 && !CanDeleteProfile(ProfilesThatCount(two, deleting)), "the second dialog finds one Profile left that counts, and is refused");
  deleting.End("Default");
  Check(ProfilesThatCount(two, deleting) == 2, "a deletion called off counts again");
  Check(!deleting.Begin("Default") || !deleting.Begin("Default"), "a deletion is in progress once: a second dialog on the same Profile does not begin another");
  deleting.End("Default");

  // A Profile an import is still making is listed but is not one a person could use.
  std::vector<ProfileFacts> importing = {{"Default"}, {"Profile 2", /*omitted=*/true}};
  Check(ProfilesThatCount(importing, InProgress()) == 1 && !CanDeleteProfile(ProfilesThatCount(importing, InProgress())), "with one visible Profile and an import in progress, the visible one is not deleted");
  std::vector<ProfileFacts> marked = {{"Default"}, {"Profile 2", false, false, /*marked_for_deletion=*/true}};
  Check(ProfilesThatCount(marked, InProgress()) == 1 && !CanDeleteProfile(1), "a Profile Chromium has marked for deletion does not count");
  std::vector<ProfileFacts> temporary = {{"Default"}, {"Profile 2", false, /*ephemeral=*/true}};
  Check(ProfilesThatCount(temporary, InProgress()) == 1, "a Profile that goes when the browser quits does not count");
  std::vector<ProfileFacts> three = {{"Default"}, {"Profile 2"}, {"Profile 3"}};
  InProgress one;
  one.Begin("Default");
  Check(CanDeleteProfile(ProfilesThatCount(three, one)), "with three Profiles and one being deleted, another can be deleted");
  one.Begin("Profile 2");
  Check(!CanDeleteProfile(ProfilesThatCount(three, one)), "and then the last is refused");

  // No Space is moved into a Profile whose deletion has been confirmed.
  InProgress being;
  being.Begin("Profile 2");
  Check(!MayReceiveSpaces("Profile 2", being) && MayReceiveSpaces("Default", being), "a Profile being deleted takes no Spaces; another does");
  being.End("Profile 2");
  Check(MayReceiveSpaces("Profile 2", being), "a deletion called off takes them again");
  // Two deletions at once, each moving its Spaces into the other: the second is refused as soon as the first is confirmed.
  InProgress both;
  both.Begin("Default");
  Check(!MayReceiveSpaces("Default", both), "the Profile being deleted first cannot receive what the second deletion moves");

  // What arrived since the person confirmed is never deleted unseen.
  // What arrived since the person confirmed is told by identity: a pin replaced by another is something that arrived, though the count is the same.
  const Content seen{{"s1", "s2", "s3"}, {"f1"}, {"p1", "p2", "p3", "p4", "p5"}};
  Check(!ContentArrived(seen, seen), "nothing arrived: the same");
  Check(!ContentArrived(seen, {{"s1", "s2"}, {"f1"}, {"p1", "p2", "p3", "p4"}}), "nothing arrived: less");
  Check(ContentArrived(seen, {{"s1", "s2", "s3", "s4"}, {"f1"}, {"p1"}}) && ContentArrived(seen, {{"s1"}, {"f1", "f2"}, {"p1"}}) && ContentArrived(seen, {{"s1"}, {"f1"}, {"p1", "p6"}}), "a Space, a folder or a pin arrived");
  Check(ContentArrived(seen, {{"s1", "s2", "s3"}, {"f1"}, {"p1", "p2", "p3", "p4", "pNEW"}}), "a pin replaced by another, the count unchanged: it arrived");
  Check(ContentArrived(seen, {{"s1", "s2", "sNEW"}, {"f1"}, {"p1"}}), "a Space replaced by another, the count unchanged: it arrived");
  Check(!LeftAfterEveryMove({{"home"}, {}, {}}, std::nullopt) && !LeftAfterEveryMove({{}, {}, {}}, std::nullopt) && LeftAfterEveryMove({{"home", "other"}, {}, {}}, std::nullopt) && LeftAfterEveryMove({{"home"}, {"f"}, {}}, std::nullopt) && LeftAfterEveryMove({{"home"}, {}, {"p"}}, std::nullopt),
        "after every Space moved only the empty Home is left: a Space, a folder or a pin more is something that stayed");
  // What a move copied is looked at again before the old Profile loses the Space: by identity, and by EVERYTHING the destination was given of each (every field of the pin's record).
  const auto pin = [](const char* identity, const char* address, std::u16string name = u"", std::u16string emoji = u"", const char* folder = "", int64_t snooze = 0) {
    PinRecord record;
    record.identity = identity;
    record.address = address;
    record.name = std::move(name);
    record.emoji = std::move(emoji);
    record.folder = folder;
    record.pinned = true;
    record.snooze_until_ms = snooze;
    record.position = 1;
    return record;
  };
  const std::string plain = PinFingerprint(pin("p1", "https://example.com/a"));
  const MoveContent copied{"{\"id\":\"s\",\"name\":\"Reading\"}", {{"f1", "{\"id\":\"f1\",\"name\":\"Saved\"}"}, {"f2", "{\"id\":\"f2\",\"name\":\"Later\"}"}}, {{"p1", plain}, {"p2", PinFingerprint(pin("p2", "https://example.com/b", u"Docs", u"", "f1"))}}, {{"t1", plain}}, {"p1|p2|"}};
  Check(!SourceChangedSinceCopy(copied, copied), "the old Profile's Space as it was copied: no change");
  MoveContent now = copied;
  now.folders["f3"] = "New";
  Check(SourceChangedSinceCopy(copied, now), "a folder added after the copy was made (from another window while the receiving Profile loaded) is a change");
  now = copied;
  now.pins.erase("p1");
  now.pins["pNEW"] = plain;
  Check(SourceChangedSinceCopy(copied, now), "a pin replaced by another, the count unchanged, is a change");
  now = copied;
  now.pins["p3"] = plain;
  Check(SourceChangedSinceCopy(copied, now), "a pin added is a change");
  now = copied;
  now.today["t2"] = plain;
  Check(SourceChangedSinceCopy(copied, now), "a Today page added is a change");
  now = copied;
  now.folders.erase("f2");
  Check(SourceChangedSinceCopy(copied, now), "a folder gone is a change");
  // The same pin changed after the copy was made is a change too: the destination keeps the old value.
  now = copied;
  now.pins["p1"] = PinFingerprint(pin("p1", "https://example.com/a", u"", u"", "", 1'900'000'000'000));
  Check(SourceChangedSinceCopy(copied, now), "a pin snoozed after the copy was made is a change");
  now = copied;
  now.pins["p1"] = PinFingerprint(pin("p1", "https://example.com/a", u"My name"));
  Check(SourceChangedSinceCopy(copied, now), "a pin renamed after the copy was made is a change");
  now = copied;
  now.pins["p2"] = PinFingerprint(pin("p2", "https://example.com/b", u"Docs", u"\U0001F4C4", "f1"));
  Check(SourceChangedSinceCopy(copied, now), "a pin given an emoji is a change");
  now = copied;
  now.pins["p2"] = PinFingerprint(pin("p2", "https://example.com/b", u"Docs", u"", "f2"));
  Check(SourceChangedSinceCopy(copied, now), "a pin moved to another folder is a change");
  // The third review's fourth finding: "Replace Pinned URL with Current Page" in another window changes only the saved address.
  now = copied;
  now.pins["p1"] = PinFingerprint(pin("p1", "https://example.com/replaced"));
  Check(SourceChangedSinceCopy(copied, now), "a pin whose saved address was replaced after the copy was made is a change");
  now = copied;
  now.pins["p2"] = PinFingerprint(pin("p2", "https://example.com/b", u"Docs", u"", "f1")).append("");
  Check(!SourceChangedSinceCopy(copied, now), "the same record again is no change");
  now = copied;
  now.space = "{\"id\":\"s\",\"name\":\"Renamed\"}";
  Check(SourceChangedSinceCopy(copied, now), "the Space renamed is a change");
  now = copied;
  now.space = "{\"id\":\"s\",\"name\":\"Reading\",\"theme\":\"x\"}";
  Check(SourceChangedSinceCopy(copied, now), "a field of the Space's record that is not its name (a theme, one added later) is a change: the record is compared whole");
  now = copied;
  now.folders["f1"] = "{\"id\":\"f1\",\"name\":\"Saved\",\"collapsed\":true}";
  Check(SourceChangedSinceCopy(copied, now), "a field of a folder's record that is not its name or its parent is a change: the record is compared whole");
  now = copied;
  now.folders["f1"] = "{\"id\":\"f1\",\"name\":\"Renamed\"}";
  Check(SourceChangedSinceCopy(copied, now), "a folder renamed is a change");
  now = copied;
  now.splits = {"p1|"};
  Check(SourceChangedSinceCopy(copied, now), "a page taken out of a split view (or put in one) is a change");
  // Every field of a pin's record takes part: change each in turn.
  {
    PinRecord base = pin("p1", "https://example.com/a", u"n", u"\U0001F4C4", "f1", 5);
    base.title = "Stored title";
    const std::string baseline = PinFingerprint(base);
    const auto differs = [&](const std::function<void(PinRecord*)>& change, const char* what) {
      PinRecord changed = base;
      change(&changed);
      Check(PinFingerprint(changed) != baseline, what);
    };
    differs([](PinRecord* p) { p->identity = "p9"; }, "a pin's identity is part of its fingerprint");
    differs([](PinRecord* p) { p->address = "https://example.com/other"; }, "its saved address");
    differs([](PinRecord* p) { p->title = "Another stored title"; }, "its stored title");
    differs([](PinRecord* p) { p->folder = "f2"; }, "its folder");
    differs([](PinRecord* p) { p->name = u"m"; }, "its name");
    differs([](PinRecord* p) { p->emoji = u"\U0001F600"; }, "its emoji");
    differs([](PinRecord* p) { p->pinned = false; }, "whether it is pinned");
    differs([](PinRecord* p) { p->favorite = true; }, "whether it is a Favorite");
    differs([](PinRecord* p) { p->title_is_pages_own = true; }, "whether its title is the page's own");
    differs([](PinRecord* p) { p->snooze_until_ms = 6; }, "its snooze");
    differs([](PinRecord* p) { p->added_ms = 7; }, "when it was added");
    differs([](PinRecord* p) { p->position = 2; }, "its place among the Space's pages");
    // The title of an open page is the page's own and changes by itself: it is left out, so an unread count does not take a move back; the title of one that is not open is stored and is compared.
    PinRecord open = base;
    open.title_is_pages_own = true;
    PinRecord retitled = open;
    retitled.title = "(3) Inbox";
    Check(PinFingerprint(open) == PinFingerprint(retitled), "an open page's title changing by itself (an unread count) is no change");
  }
  Check(PinFingerprint(pin("a", "x", u"a")) != PinFingerprint(pin("a", "x", u"", u"a")) && PinFingerprint(pin("a", "x", u"a", u"b")) != PinFingerprint(pin("a", "x", u"ab")), "a name and an emoji are told apart in a fingerprint");
  PinRecord run_together_a = pin("a", "bc"), run_together_b = pin("ab", "c");
  Check(PinFingerprint(run_together_a) != PinFingerprint(run_together_b), "one field cannot run into the next: the values are length-prefixed");
}

// A pin the Profile keeps for the Space that no window holds (the review's second round, finding 1): the same rule as for a pinned tab.
void ARetainedOnlyPin() {
  const auto verdict = [](bool favorite, const char* address) {
    const GURL url(address);
    return RetainedPinInAMove(favorite, IsSavablePinURL(url));
  };
  Check(verdict(false, "https://example.com/a") == MovePage::kCarried && verdict(false, "file:///tmp/x.pdf") == MovePage::kCarried && verdict(false, "chrome://extensions") == MovePage::kCarried, "a retained-only pin with a pin address is carried");
  Check(verdict(false, "data:text/plain,x") == MovePage::kStops && verdict(false, "blob:https://example.com/x") == MovePage::kStops && verdict(false, "javascript:void(0)") == MovePage::kStops,
        "a retained-only data: pin (which the Profile accepts to keep, and the Space's removal forgets) stops the move: it is not lost");
  Check(verdict(true, "data:text/plain,x") == MovePage::kLeftBehind && verdict(true, "https://example.com/a") == MovePage::kLeftBehind, "a Favorite stays with its Profile, whatever its address");

}

// ---------------------------------------------------------------- Favorites --

void Favorites() {
  ProfileCounts c;
  c.spaces = 1;
  c.pins = 0;
  c.favorites = 2;
  c.passwords = 0;
  const std::u16string text = ConfirmationText(c);
  Check(Has(text, u"2 Favorites") && Has(text, u"its Favorites are removed with it") && Has(text, u"not moved with its Spaces"), "the sentence counts Favorites and says that they are removed with the Profile");
  c.favorites = 1;
  const std::u16string one = ConfirmationText(c);
  Check(Has(one, u"1 Favorite,") && Has(one, u"its Favorite is removed with it"), "one Favorite is singular");
  c.favorites = 0;
  Check(!Has(ConfirmationText(c), u"Favorite"), "no Favorites: nothing is said");
  c.favorites = std::nullopt;
  Check(!Has(ConfirmationText(c), u"Favorite"), "Favorites not known: nothing is said");
  // A Favorite is no reason to ask where the Spaces go, and no content a move would carry.
  Check(!SpacesHoldContent(0, 0, false) && !OffersSpaceChoice(1, SpacesHoldContent(0, 0, false)), "an empty Home and a Favorite: the Spaces are not asked about");
  Check(SpacesHoldContent(1, 0, false) && SpacesHoldContent(0, 1, false) && SpacesHoldContent(0, 0, true) && SpacesHoldContent(std::nullopt, 0, false), "a pin, a folder, a page open, or pins not known: the Spaces hold content");
}

// Findings 6 and 13 and the second review's points 1 and 4: what the person asked to delete is kept with the Profile's id (read from the Profile itself) and its folder, and acts on nobody else.
void AskedDeletions() {
  constexpr char kC[] = "33333333-3333-4333-8333-333333333333";
  const std::vector<AskedDeletion> both = {{kA, "Profile 2"}, {kC, "Profile 3"}};
  Check(ParseAsked(SerializeAsked(both)) == both, "the intent keeps the id and the folder");
  Check(ParseAsked("{\"folders\":[\"Profile 4\"]}").empty() && ParseAsked("not json").empty() && ParseAsked("{\"deletions\":[{\"id\":\"x\",\"folder\":\"Profile 2\"}]}").empty() && ParseAsked("{\"deletions\":[{\"id\":\"\",\"folder\":\"Profile 2\"}]}").empty() &&
        ParseAsked("{\"deletions\":[{\"id\":\"" + std::string(kA) + "\",\"folder\":\"../x\"}]}").empty(), "text that is not whole, a folder with no id, an id that is none and a folder that is not plain ask for nothing");
  // A folder two Profiles have lived in: the intent is for the id it was read with, and for nobody else.
  const std::map<std::string, std::string> known = {{kA, "Profile 2"}, {kB, "Profile 2"}, {kC, "Profile 3"}};
  Check(AskedEntryFor({{kA, "Profile 2"}}, kA, "Profile 2").has_value(), "the Profile the person asked about is the one deleted");
  Check(!AskedEntryFor({{kA, "Profile 2"}}, kB, "Profile 2").has_value() && !AskedEntryFor({{kA, "Profile 2"}}, kA, "Profile 3").has_value() && !AskedEntryFor({{kA, "Profile 2"}}, "", "Profile 2").has_value(), "another Profile of that folder, another folder, or no id: nobody");
  // When an intent may go (never on a guess, never for an entry that is only in memory).
  const AskedDeletion asked_a{kA, "Profile 2"}, asked_new{"44444444-4444-4444-8444-444444444444", "Profile 8"};
  const DeletedList on_disk = {{.id = kA, .folder = "Profile 2"}}, waiting_on_disk = {{.id = kA, .folder = "Profile 2", .waiting = true}};
  Check(AskedEntryIsSettled(asked_a, false, false, true, known, on_disk), "the list has the Profile as a certain entry on disk");
  Check(!AskedEntryIsSettled(asked_a, false, false, true, known, waiting_on_disk), "a waiting entry is not that: the deletion is not certain");
  Check(!AskedEntryIsSettled(asked_a, false, false, true, known, {}), "an entry only in memory is not on disk: the list is not asked");
  Check(AskedEntryIsSettled(asked_a, /*folder_is_this_profile_now=*/true, true, true, known, {}), "the Profile is still there: the deletion did not start, the intent goes");
  Check(!AskedEntryIsSettled(asked_a, false, true, true, known, {}), "the folder is on disk and is not that Profile: left");
  Check(!AskedEntryIsSettled(asked_new, false, false, /*record_readable=*/false, known, {}), "a record that could not be read decides nothing");
  Check(AskedEntryIsSettled(asked_new, false, false, true, known, {}), "an id the host never read: nothing of it was sent");
  // A start that finds the folder gone deletes only the Profile that was asked about.
  const DeletedList nuked = UnlistedNukedProfiles({"Profile 2"}, known, {});
  size_t asked_of_them = 0;
  for (const DeletedProfile& profile : nuked) asked_of_them += AskedEntryFor({{kA, "Profile 2"}}, profile.id, profile.folder).has_value();
  Check(nuked.size() == 2 && asked_of_them == 1, "a start that finds the folder gone deletes only the Profile that was asked about");
}

}  // namespace

int main() {
  base::AtExitManager exit_manager;
  base::i18n::InitializeICU();
  TypedName();
  Counts();
  Spaces();
  BeforeTheDelete();
  SyncStates();
  Moves();
  TheList();
  Reconciling();
  TheWritesOfAMove();
  ASecondMove();
  OnlyWhatIsSafeLeavesTheOldProfile();
  ProfilesBeingDeleted();
  Favorites();
  PagesInAMove();
  ARetainedOnlyPin();
  TheSecondReviewsRules();
  APurgeWhoseLogsAreNotTruncated();
  SnapshotsAreNotMoved();
  ImportedPagesNeverOpened();
  RollbackKeepsWhatIsTheirs();
  TheFourthReviewsRules();
  TheFifthReviewsRules();
  AskedDeletions();
  printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
