// Copyright 2026 Crescent Authors. MIT License.
// The pure rules of deleting a Profile (crescent/profile_delete_policy.h): the typed name, the sentence that counts what goes, the choice for Spaces, what a failing send before the delete
// does, and the host's list of deleted Profiles with what a start does with it. Synthetic values.
#include <stdio.h>

#include <algorithm>
#include <array>
#include <functional>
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
#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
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
  Check(TypedTextNote(1) == u"1 page may have text you typed that isn't sent or saved. If the Spaces move, it opens anew, without that text." &&
            TypedTextNote(3) == u"3 pages may have text you typed that isn't sent or saved. If the Spaces move, they open anew, without that text.",
        "typed text that does not go with the Spaces is told");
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

// The three files a move changes, as the browser writes them: each has the value it has in memory and the values it has had since it was last written; a crash leaves on disk any of the
// values from the last forced commit to now (the browser's own timer may commit any file at any time, up to ten seconds after a change, and a forced commit is the only thing that says a
// value is on disk).
// The fourth file is the receiving Profile's session, which holds the moved pins ("pins") once they are in its tab strip and has them on disk only when its writer has run: Chromium's timer
// (half a second after a change, at any point of the walk) or the move's own forced write (MoveStep::kReceivingSessionWritten).
enum File { kLocal = 0, kReceiving = 1, kOld = 2, kSession = 3 };
using Registry = std::set<std::string>;
struct Disk {
  Registry local, receiving, old, session;
};

struct Files {
  std::array<Registry, 4> mem;
  std::array<std::vector<Registry>, 4> versions;
  std::array<size_t, 4> forced = {0, 0, 0, 0};
  void Start(const Registry& local, const Registry& receiving, const Registry& old, const Registry& session = {}) {
    mem[kLocal] = local;
    mem[kReceiving] = receiving;
    mem[kOld] = old;
    mem[kSession] = session;
    for (int f = 0; f < 4; ++f) versions[f] = {mem[f]};
  }
  void Changed(int f) { versions[f].push_back(mem[f]); }
  void Forced(int f) { forced[f] = versions[f].size() - 1; }
};

struct Ids {
  std::string old_id = "S", adopted = "S", own = "";  // `own`: the receiving Profile's Space that has the old id, when the move had to give the Space another
};

// The start's repair, as the browser makes it: by the journal and the two registries (by the ids each holds the Space under); it goes by RepairSteps.
MoveJournalEntry EntryOf(const Ids& ids) {
  return {"Default", "Profile 2", ids.old_id, ids.adopted};
}

bool g_mark_dead = true;  // a rollback records the Space's id as dead in the same write that removes it (the browser does; the walk can be asked for the old behaviour)

void Repair(Disk* disk, const Ids& ids) {
  if (disk->local.empty()) return;
  const MoveJournalEntry entry = EntryOf(ids);
  if (RepairEntryOf(entry, disk->old, disk->receiving) == MoveRepair::kRollBack) {
    disk->receiving.erase(IdToTakeOut(entry));
    if (g_mark_dead) disk->receiving.insert("dead:" + IdToTakeOut(entry));
  }
  disk->local.clear();
}

int g_lost = 0, g_both = 0, g_own = 0, g_journal = 0, g_double = 0, g_points = 0, g_pins = 0, g_orphans = 0;

void Judge(const Disk& crashed, const Ids& ids, bool inside_repair) {
  Disk after = crashed;
  Repair(&after, ids);
  ++g_points;
  const bool has_old = after.old.count(ids.old_id) > 0 && !(ids.adopted == ids.old_id && false);
  const bool has_new = after.receiving.count(ids.adopted) > 0;
  if (!has_old && !has_new) ++g_lost;                                    // the Space is in neither registry
  if (!has_old && has_new && after.session.count("pins") == 0) ++g_pins;  // the receiving Profile has the Space and, after a restart, not its pins
  // The receiving Profile's session has the pins, the move was taken back (the Space is not in its registry) and the Space is not marked dead: the pins are restored into Home, duplicates of the ones
  // the old Profile still has.
  if (after.session.count("pins") > 0 && !has_new && after.receiving.count("dead:" + ids.adopted) == 0) ++g_orphans;
  if (has_old && has_new) ++g_both;                                      // in both, with nothing left to say so
  if (!ids.own.empty() && after.receiving.count(ids.own) == 0) ++g_own;  // the receiving Profile's own Space was removed
  if (!after.local.empty()) ++g_journal;                                 // the entry is still there
  Disk again = after;
  Repair(&again, ids);
  if (again.receiving != after.receiving || again.old != after.old || again.local != after.local) ++g_double;
  (void)inside_repair;
}

// What this models is the registry of each Profile and the journal: not the moved pins (the receiving Profile's session writer saves them on its own time; the known limit is in profile_delete_policy.h).
// Walks every crash point of `steps` (each point with every disk the browser's timers could have left) and, for each, every crash inside the repair that follows. `fail_at`: the index of a
// step whose commit does not reach the disk although its callback comes (Chromium answers after the pending I/O whether or not the write worked; -1 for none). With `recover` the move reads the
// file back, finds the commit is not there and takes the steps of RecoveryAfterUnheldCommit; without it the move goes on as if it was (what the first build of this did).
bool IsCommit(MoveStep step) {
  return step == MoveStep::kJournalCommitted || step == MoveStep::kReceivingCommitted || step == MoveStep::kReceivingSessionWritten || step == MoveStep::kOldCommitted || step == MoveStep::kUndoCommitted || step == MoveStep::kClearCommitted;
}

void Walk(const std::vector<MoveStep>& steps, const Ids& ids, int fail_at = -1, bool recover = true) {
  Files files;
  Registry receiving = {ids.own.empty() ? std::string("T") : ids.own, "T"};
  files.Start({}, receiving, {ids.old_id, "U"});
  const auto crash = [&]() {
    // every combination of the values each file may hold on disk now
    for (const Registry& local : std::vector<Registry>(files.versions[kLocal].begin() + files.forced[kLocal], files.versions[kLocal].end())) {
      for (const Registry& rec : std::vector<Registry>(files.versions[kReceiving].begin() + files.forced[kReceiving], files.versions[kReceiving].end())) {
        for (const Registry& old : std::vector<Registry>(files.versions[kOld].begin() + files.forced[kOld], files.versions[kOld].end())) {
         for (const Registry& session : std::vector<Registry>(files.versions[kSession].begin() + files.forced[kSession], files.versions[kSession].end())) {
          Disk disk{local, rec, old, session};
          Judge(disk, ids, false);
          // a crash inside the repair: it is made again at the next start from whatever it left
          Files repair;
          repair.Start(disk.local, disk.receiving, disk.old, disk.session);
          if (!disk.local.empty() && RepairEntryOf(EntryOf(ids), disk.old, disk.receiving) == MoveRepair::kRollBack) {
            const std::vector<MoveStep> steps = RepairSteps();
            const auto inner = [&](const Files& f) {
              for (const Registry& l : std::vector<Registry>(f.versions[kLocal].begin() + f.forced[kLocal], f.versions[kLocal].end()))
                for (const Registry& r : std::vector<Registry>(f.versions[kReceiving].begin() + f.forced[kReceiving], f.versions[kReceiving].end()))
                  Judge(Disk{l, r, f.versions[kOld].back(), f.versions[kSession].back()}, ids, true);
            };
            for (MoveStep step : steps) {
              switch (step) {
                case MoveStep::kReceivingUndone: repair.mem[kReceiving].erase(IdToTakeOut(EntryOf(ids))); if (g_mark_dead) repair.mem[kReceiving].insert("dead:" + IdToTakeOut(EntryOf(ids))); repair.Changed(kReceiving); break;
                case MoveStep::kUndoCommitted: repair.Forced(kReceiving); break;
                case MoveStep::kJournalCleared: repair.mem[kLocal].clear(); repair.Changed(kLocal); break;
                case MoveStep::kClearCommitted: repair.Forced(kLocal); break;
                default: break;
              }
              inner(repair);
            }
          }
         }
        }
      }
    }
  };
  const auto apply = [&](MoveStep step, bool commit_fails) {
    switch (step) {
      case MoveStep::kJournalWritten: files.mem[kLocal] = {"J"}; files.Changed(kLocal); break;
      case MoveStep::kJournalCommitted: if (!commit_fails) files.Forced(kLocal); break;
      case MoveStep::kReceivingAdopted: files.mem[kReceiving].insert(ids.adopted); files.Changed(kReceiving); break;
      case MoveStep::kReceivingCommitted:
        if (!commit_fails) files.Forced(kReceiving);
        // The pins are put in the receiving Profile's tab strip now; its session writer will write them on its own time (a change, and any of its values may be on disk at a crash).
        files.mem[kSession] = {"pins"};
        files.Changed(kSession);
        break;
      case MoveStep::kReceivingSessionWritten: if (!commit_fails) files.Forced(kSession); break;  // made to write now, and waited for (or the answer did not hold: SessionWriteHeld)
      case MoveStep::kOldRemoved: files.mem[kOld].erase(ids.old_id); files.Changed(kOld); break;
      case MoveStep::kOldCommitted: if (!commit_fails) files.Forced(kOld); break;
      case MoveStep::kReceivingUndone: files.mem[kReceiving].erase(ids.adopted); if (g_mark_dead) files.mem[kReceiving].insert("dead:" + ids.adopted); files.Changed(kReceiving); break;
      case MoveStep::kUndoCommitted: if (!commit_fails) files.Forced(kReceiving); break;
      case MoveStep::kJournalCleared: files.mem[kLocal].clear(); files.Changed(kLocal); break;
      case MoveStep::kClearCommitted: if (!commit_fails) files.Forced(kLocal); break;
    }
  };
  crash();  // before the first step
  for (size_t i = 0; i < steps.size(); ++i) {
    const bool fails = static_cast<int>(i) == fail_at && IsCommit(steps[i]);
    apply(steps[i], fails);
    crash();
    if (fails && recover) {
      for (MoveStep step : RecoveryAfterUnheldCommit(steps[i])) {
        apply(step, false);
        crash();
      }
      return;
    }
  }
}

// Every legal sequence of steps, from the start to the end: a move that finishes, one taken back after the receiving Profile's disk has the Space, one taken back before it has, one that stops
// before it has anything.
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

void TheWritesOfAMove() {
  // The order of a move's writes is safe at every crash point, whichever ids the Space has in the two Profiles.
  struct Case {
    const char* name;
    Ids ids;
  };
  const Case cases[] = {{"the receiving Profile does not have the id", {"S", "S", ""}}, {"the receiving Profile already has a Space with that id (the moved one is given another)", {"S", "S2", "S"}}};
  for (const Case& c : cases) {
    for (const bool completed : {true, false}) {
      g_lost = g_both = g_own = g_journal = g_double = g_points = g_pins = g_orphans = 0;
      Walk(MoveSteps(completed), c.ids);
      const std::string what = std::string(completed ? "a move that finishes" : "a move taken back") + ", " + c.name;
      Check(g_points > 20, (what + ": the crash points are walked").c_str());
      Check(g_lost == 0, (what + ": the Space is never in neither registry").c_str());
      Check(g_pins == 0, (what + ": the receiving Profile never has the Space without its pins, whatever its session timer has written").c_str());
      Check(g_orphans == 0, (what + ": a move taken back leaves no restored pin of its Space behind (the Space's id is dead from the same write that removed it)").c_str());
      Check(g_both == 0, (what + ": nor in both, once the start has put it right").c_str());
      Check(g_own == 0, (what + ": the receiving Profile's own Space is never removed").c_str());
      Check(g_journal == 0, (what + ": the journal is empty after the repair").c_str());
      Check(g_double == 0, (what + ": a second repair changes nothing").c_str());
    }
    // And every legal sequence, the ones that stop on the way too.
    std::vector<std::vector<MoveStep>> all;
    std::vector<MoveStep> path;
    Paths(std::nullopt, &path, &all);
    Check(all.size() == 6, "there are six legal sequences of steps: two that stop before the receiving Profile has the Space (before and after the journal's commit), three taken back (before its commit, after it, after its session was written) and one that finishes");
    g_lost = g_both = g_own = g_journal = g_double = g_points = g_pins = g_orphans = 0;
    for (const std::vector<MoveStep>& steps : all) Walk(steps, c.ids);
    Check(g_lost == 0 && g_both == 0 && g_own == 0 && g_journal == 0 && g_double == 0 && g_pins == 0 && g_orphans == 0, (std::string("every legal sequence, ") + c.name + ": nothing lost, in both, removed or left, the pins always with the Space and none left behind by a move taken back").c_str());
  }
  // The legal sequences include the two the move uses.
  std::vector<std::vector<MoveStep>> all;
  std::vector<MoveStep> path;
  Paths(std::nullopt, &path, &all);
  Check(std::find(all.begin(), all.end(), MoveSteps(true)) != all.end() && std::find(all.begin(), all.end(), MoveSteps(false)) != all.end(), "a move and a move taken back are legal sequences");
  Check(std::find(all.begin(), all.end(), RepairSteps()) == all.end(), "(the repair is not one of a move's: it has its own start)");
  Check(MoveStepMayFollow(std::nullopt, RepairSteps().front()), "a repair may start at the undo");

  // A commit whose write does not reach the disk although its callback comes (the review's third finding: the receiving Profile's Preferences cannot be written, say). The move reads the file
  // back, finds it is not there, and takes RecoveryAfterUnheldCommit: at every such failure, in every legal sequence, with and without an id collision, the Space is never lost.
  for (const Case& c2 : cases) {
    std::vector<std::vector<MoveStep>> every;
    std::vector<MoveStep> walk_path;
    Paths(std::nullopt, &walk_path, &every);
    int failures_walked = 0;
    g_lost = g_both = g_own = g_journal = g_double = g_points = g_pins = g_orphans = 0;
    for (const std::vector<MoveStep>& steps : every) {
      for (size_t i = 0; i < steps.size(); ++i) {
        if (!IsCommit(steps[i])) continue;
        Walk(steps, c2.ids, static_cast<int>(i), /*recover=*/true);
        ++failures_walked;
      }
    }
    Check(failures_walked >= 10 && g_lost == 0 && g_both == 0 && g_own == 0 && g_journal == 0 && g_double == 0,
          (std::string("a commit that fails with its callback, at every step of every sequence, ") + c2.name + ": nothing lost, in both, removed or left").c_str());
  }
  // The first build went on as if the commit had held: the same walk finds the Space lost (the receiving Profile's write failed, then the old Profile's removal and the entry's clearing went
  // through), and in both registries with no entry to say so (the old Profile's removal failed, then the entry was cleared).
  g_lost = g_both = g_own = g_journal = g_double = g_points = g_pins = g_orphans = 0;
  Walk(MoveSteps(true), {"S", "S", ""}, /*fail_at=*/3, /*recover=*/false);
  Check(g_lost > 0, "going on after the receiving Profile's write failed loses the Space: the walk sees it");
  g_lost = g_both = g_own = g_journal = g_double = g_points = g_pins = g_orphans = 0;
  Walk(MoveSteps(true), {"S", "S", ""}, /*fail_at=*/6, /*recover=*/false);
  Check(g_both > 0, "going on after the old Profile's removal failed leaves the Space in both with no entry: the walk sees it");
  // What a commit has to have put on disk, and what is done when it did not.
  MoveDisk disk;
  Check(!CommitHeld(MoveStep::kJournalCommitted, disk) && !CommitHeld(MoveStep::kReceivingCommitted, disk) && !CommitHeld(MoveStep::kOldCommitted, disk) && CommitHeld(MoveStep::kUndoCommitted, disk) && CommitHeld(MoveStep::kClearCommitted, disk), "nothing on disk: no commit that was to put something there held");
  disk = {true, true, false};
  Check(!CommitHeld(MoveStep::kJournalCommitted, disk) && CommitHeld(MoveStep::kReceivingCommitted, disk) && CommitHeld(MoveStep::kOldCommitted, disk) && !CommitHeld(MoveStep::kUndoCommitted, disk) && !CommitHeld(MoveStep::kClearCommitted, disk), "the receiving Profile's copy and the old Profile's loss on disk: those commits held, and a move does not begin from there");
  disk = {true, true, true};
  Check(!CommitHeld(MoveStep::kOldCommitted, disk), "the old Profile still holding the Space on disk: its removal did not hold");
  disk = {true, false, false};
  Check(!CommitHeld(MoveStep::kJournalCommitted, disk), "the entry on disk and the Space not in the old Profile's file (its write failed): the move does not begin");
  disk = {true, false, true};
  Check(CommitHeld(MoveStep::kJournalCommitted, disk) && !CommitHeld(MoveStep::kReceivingCommitted, disk), "the receiving Profile without the Space on disk: its commit did not hold");
  for (MoveStep failed : {MoveStep::kJournalCommitted, MoveStep::kReceivingCommitted, MoveStep::kReceivingSessionWritten}) {
    // from the step before the failed commit (or the session write that did not hold), every recovery step is one that may follow
    std::optional<MoveStep> at = failed == MoveStep::kJournalCommitted ? MoveStep::kJournalWritten : failed == MoveStep::kReceivingCommitted ? MoveStep::kReceivingAdopted : MoveStep::kReceivingCommitted;
    bool legal = true;
    for (MoveStep step : RecoveryAfterUnheldCommit(failed)) {
      legal = legal && MoveStepMayFollow(at, step);
      at = step;
    }
    Check(legal && at == MoveStep::kClearCommitted, "the recovery after a commit that did not hold is a legal sequence that ends with the entry cleared and committed");
  }
  Check(RecoveryAfterUnheldCommit(MoveStep::kOldCommitted).empty() && RecoveryAfterUnheldCommit(MoveStep::kUndoCommitted).empty(), "a loss that cannot be undone leaves the entry for the next start");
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
  }
  Check(LocalStateHasEntry("{\"crescent\":{\"pending_space_moves\":[{\"source\":\"Default\",\"target\":\"Profile 1\",\"space\":\"11111111-1111-4111-8111-111111111111\",\"adopted\":\"22222222-2222-4222-8222-222222222222\"}]}}", written),
        "Local State's text with the entry has it");
  Check(!LocalStateHasEntry("{\"crescent\":{\"pending_space_moves\":[]}}", written) && !LocalStateHasEntry("{}", written) && !LocalStateHasEntry("not json", written) &&
            !LocalStateHasEntry("{\"crescent\":{\"pending_space_moves\":[{\"source\":\"Default\",\"target\":\"Profile 1\",\"space\":\"11111111-1111-4111-8111-111111111111\",\"adopted\":\"other\"}]}}", written),
        "a text without it, or with another's, or damaged, does not");
  Check(PreferencesHaveSpace("{\"crescent\":{\"workspace_registry\":{\"version\":1,\"spaces\":[{\"id\":\"a\",\"name\":\"Home\"},{\"id\":\"b\",\"name\":\"Reading\"}]}}}", "b") &&
            !PreferencesHaveSpace("{\"crescent\":{\"workspace_registry\":{\"version\":1,\"spaces\":[{\"id\":\"a\",\"name\":\"Home\"}]}}}", "b") && !PreferencesHaveSpace("{}", "b") && !PreferencesHaveSpace("", "b"),
        "a Preferences text has the Space when its registry lists the id");

  // The moved pins are in the receiving Profile's tab strip and its session writer saves them on a half-second timer: a move that lets the old Profile lose the Space before the session is written (the
  // order of the build under the third review) has a crash point with the Space in the receiving Profile and the pins nowhere. The walk sees it; with the forced write it does not.
  {
    using S = MoveStep;
    const std::vector<MoveStep> without_session = {S::kJournalWritten, S::kJournalCommitted, S::kReceivingAdopted, S::kReceivingCommitted, S::kOldRemoved, S::kOldCommitted, S::kJournalCleared, S::kClearCommitted};
    g_lost = g_both = g_own = g_journal = g_double = g_points = g_pins = g_orphans = 0;
    Walk(without_session, {"S", "S", ""});
    Check(g_pins > 0, "without the forced session write, the walk finds a crash that leaves the Space in the receiving Profile without its pins");
    g_lost = g_both = g_own = g_journal = g_double = g_points = g_pins = g_orphans = 0;
    Walk(MoveSteps(true), {"S", "S", ""});
    Check(g_pins == 0, "with it, no crash point does");
    // The third review's session cases. A forced write that did not hold (the backend answered while an encrypted append waited in memory for the key, or reported an error): the move does not go on.
    const std::vector<MoveStep> steps_ok = MoveSteps(true);
    const int session_index = static_cast<int>(std::find(steps_ok.begin(), steps_ok.end(), S::kReceivingSessionWritten) - steps_ok.begin());
    g_lost = g_both = g_own = g_journal = g_double = g_points = g_pins = g_orphans = 0;
    Walk(steps_ok, {"S", "S", ""}, session_index, /*recover=*/true);
    Check(g_pins == 0 && g_lost == 0 && g_both == 0 && g_orphans == 0 && g_journal == 0 && g_double == 0, "a session write that did not hold stops the move and takes it back: nothing lost, in both or left, at any crash point");
    g_lost = g_both = g_own = g_journal = g_double = g_points = g_pins = g_orphans = 0;
    Walk(steps_ok, {"S", "S", ""}, session_index, /*recover=*/false);
    Check(g_pins > 0, "going on as if it had held (the old reading of the backend's answer, with the append still queued) loses the pins: the walk sees it");
    // The old rollback removed the receiving registry's copy and left the pins its session had: they come back in Home.
    for (const std::vector<MoveStep>& taken_back : {std::vector<MoveStep>(steps_ok.begin(), steps_ok.begin() + session_index + 1)}) {
      std::vector<MoveStep> sequence = taken_back;
      for (MoveStep step : {S::kReceivingUndone, S::kUndoCommitted, S::kJournalCleared, S::kClearCommitted}) sequence.push_back(step);
      g_mark_dead = false;
      g_lost = g_both = g_own = g_journal = g_double = g_points = g_pins = g_orphans = 0;
      Walk(sequence, {"S", "S", ""});
      Check(g_orphans > 0, "a rollback that only removes the receiving Space (the old one) leaves restored pins that resolve to Home: the walk sees it");
      g_mark_dead = true;
      g_lost = g_both = g_own = g_journal = g_double = g_points = g_pins = g_orphans = 0;
      Walk(sequence, {"S", "S", ""});
      Check(g_orphans == 0, "with the id marked dead in the same write, none is left");
    }
    const std::vector<MoveStep> production = MoveSteps(true);
    const auto session_at = std::find(production.begin(), production.end(), S::kReceivingSessionWritten);
    const auto removed_at = std::find(production.begin(), production.end(), S::kOldRemoved);
    Check(session_at != production.end() && removed_at != production.end() && session_at < removed_at, "in the steps the move takes, the session is written before the old Profile loses the Space");
  }
  // What the browser did before this order (the journal and the two changes, nothing forced) is found to lose the Space and to leave it in both: the walk can see the faults.
  const std::vector<MoveStep> before = {MoveStep::kJournalWritten, MoveStep::kReceivingAdopted, MoveStep::kOldRemoved, MoveStep::kJournalCleared};
  g_lost = g_both = g_own = g_journal = g_double = g_points = g_pins = g_orphans = 0;
  Walk(before, {"S", "S", ""});
  Check(g_lost > 0 && g_both > 0, "with nothing forced, the walk finds the Space in neither registry and in both");
  g_lost = g_both = g_own = g_journal = g_double = g_points = g_pins = g_orphans = 0;
  Walk(before, {"S", "S2", "S"});
  Check(g_own > 0 || g_lost > 0, "and the receiving Profile's own Space removed or the moved one lost, when the ids collide");

  // MoveWrites refuses a step out of order.
  using S = MoveStep;
  const auto accepts = [](std::vector<MoveStep> steps) {
    MoveWrites writes;
    for (MoveStep step : steps) {
      if (!writes.Take(step)) return false;
    }
    return true;
  };
  Check(accepts(MoveSteps(true)) && accepts(MoveSteps(false)), "the writes of a move are accepted in order");
  Check(!accepts({S::kReceivingAdopted}) && !accepts({S::kJournalWritten, S::kReceivingAdopted}), "the receiving Profile is not written before the journal is committed");
  Check(!accepts({S::kJournalWritten, S::kJournalCommitted, S::kReceivingAdopted, S::kOldRemoved}), "the old Profile loses the Space only after the receiving Profile's disk has it");
  Check(!accepts({S::kJournalWritten, S::kJournalCommitted, S::kReceivingAdopted, S::kReceivingCommitted, S::kOldRemoved}), "the old Profile loses the Space only after the moved pins are in the receiving Profile's session on disk");
  Check(!accepts({S::kJournalWritten, S::kJournalCommitted, S::kReceivingAdopted, S::kReceivingCommitted, S::kReceivingSessionWritten, S::kOldRemoved, S::kJournalCleared}), "the journal is cleared only after the old Profile's removal is committed");
  Check(!accepts({S::kJournalWritten, S::kJournalCommitted, S::kReceivingAdopted, S::kReceivingCommitted, S::kReceivingSessionWritten, S::kOldRemoved, S::kOldCommitted, S::kReceivingUndone}), "a move whose old Profile has lost the Space is not taken back");
  Check(!accepts({S::kJournalWritten, S::kJournalCommitted, S::kReceivingAdopted, S::kReceivingCommitted, S::kReceivingSessionWritten, S::kReceivingUndone, S::kOldRemoved}), "nor is one taken back and finished");
  Check(accepts({S::kJournalWritten, S::kJournalCommitted, S::kReceivingAdopted, S::kReceivingCommitted, S::kReceivingSessionWritten, S::kReceivingUndone, S::kUndoCommitted, S::kJournalCleared, S::kClearCommitted}), "a move taken back after the session was written undoes the receiving Profile's copy");
  Check(accepts({S::kJournalWritten, S::kJournalCommitted, S::kJournalCleared, S::kClearCommitted}), "a move that stops before the receiving Profile has the Space only clears its entry");
  MoveWrites writes;
  writes.Take(S::kJournalWritten);
  writes.Take(S::kJournalCommitted);
  Check(!writes.ReceivingHoldsIt() && writes.JournalHeld(), "with the journal committed the receiving Profile holds nothing yet");
  writes.Take(S::kReceivingAdopted);
  Check(writes.ReceivingHoldsIt() && !writes.OldProfileLostIt(), "after the adoption it holds the Space and the old Profile has not lost it");
  writes.Take(S::kReceivingCommitted);
  Check(!writes.Take(S::kOldRemoved), "the removal does not follow the commit of the receiving Profile's registry: the pins first");
  writes.Take(S::kReceivingSessionWritten);
  Check(writes.ReceivingHoldsIt() && !writes.OldProfileLostIt(), "with the session written the receiving Profile still holds the Space and the old Profile has not lost it");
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
        "a move is taken back only when both Profiles hold the Space; it is completed (its Hub ids move) only when the old Profile has lost it and the receiving one has it");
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
    const std::vector<std::string> dead = DeadSpaceIds(WithDeadSpace({}, adopted, nullptr));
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
  base::ListValue dead;
  const std::set<std::string> left = {"p1", "p2"};
  dead = WithDeadSpace(std::move(dead), "s1", nullptr);
  dead = WithDeadSpace(std::move(dead), "s2", &left);
  dead = WithDeadSpace(std::move(dead), "s1", nullptr);
  Check(DeadSpaceIds(dead) == std::vector<std::string>({"s2", "s1"}) && IsDeadSpace(DeadSpaceIds(dead), "s1") && !IsDeadSpace(DeadSpaceIds(dead), "s3") && !IsDeadSpace(DeadSpaceIds(dead), ""), "a dead Space's id is on the list once, last");
  Check(PagesOfDeadSpace(dead, "s2") == left && !PagesOfDeadSpace(dead, "s1") && !PagesOfDeadSpace(dead, "s3"), "with the pages that are in the other Profile, where they are known");
  Check(WithDeadSpace(dead.Clone(), "", &left) == dead, "an empty id changes nothing");
  Check(DeadSpaceIds(WithoutDeadSpace(dead.Clone(), "s2")) == std::vector<std::string>({"s1"}) && WithoutDeadSpace(dead.Clone(), "zz") == dead, "a Space adopted again under that id is not dead any more");
  base::ListValue odd_entries;
  odd_entries.Append(5);
  odd_entries.Append(base::DictValue().Set("space", 7));
  Check(DeadSpaceIds(odd_entries).empty(), "an entry that names no Space is none");
  base::ListValue many;
  for (size_t i = 0; i < 200; ++i) many = WithDeadSpace(std::move(many), "d" + base::NumberToString(i), nullptr);
  Check(many.size() == 200 && IsDeadSpace(DeadSpaceIds(many), "d0") && IsDeadSpace(DeadSpaceIds(many), "d199"), "no id is ever dropped: after 200 rollbacks the oldest Space is still dead (a tab restored from it is still closed)");
  // What becomes of a tab with a dead Space's id.
  const auto what = [](bool session, const std::optional<std::set<std::string>>& pages, const std::string& page) { const DeadSpaceTab tab = WhatOfDeadSpaceTab(session, pages, page); return std::make_pair(tab.closes, tab.new_identity); };
  Check(what(true, left, "p1") == std::make_pair(true, true), "a page that is in the other Profile, brought back by a session: it closes");
  Check(what(true, left, "a file that was copied nowhere") == std::make_pair(false, false), "any other page the session has stays, as it was");
  Check(what(false, left, "p1") == std::make_pair(false, true), "a page that is in the other Profile, opened again by a person: it stays, with an identity of its own");
  Check(what(false, left, "closed before the move") == std::make_pair(false, false), "a tab closed before the Space left and opened again by a person stays, as it was");
  Check(what(true, std::nullopt, "p1") == std::make_pair(true, true) && what(false, std::nullopt, "p1") == std::make_pair(false, true), "where the pages are not known, what the session has closes, and what a person opens stays");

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
