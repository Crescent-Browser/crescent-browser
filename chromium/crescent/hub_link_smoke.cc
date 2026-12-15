// Copyright 2026 Crescent Authors. MIT License.
// The Hub's link of a held Profile and the repair of an empty minted copy (crescent/hub_link_policy.h): the order (nothing is published before the library is seeded), the made-up Home, every guard
// of the repair, a crash resumed from the state file (including one between the registry write and the phase advance, which resumes and finishes and never rolls back), pins that cannot be
// counted, a favorites or archive parent, a minted id that gained a pin before it was forgotten, and that deleting the minted id does not exclude the folder once it holds the Hub Profile's id.
// Second review: the first send after a link sends no change of the Hub Profile's name, emoji or theme (against the real publisher); the repair's trigger; an unreadable Preferences file blocks nothing
// unless a step needs it; the minted id's forget is final once the record has it; a step that was running when the Hub stopped does nothing, and does not make the Hub's folder again.
#include <stdio.h>

#include <algorithm>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/time/time.h"
#include "crescent/hub_link_policy.h"
#include "crescent/phone_sync_collect.h"
#include "crescent/profile_delete_policy.h"

namespace {

int g_checks = 0, g_failures = 0;
void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}

using crescent::hub_link::Action;
using crescent::hub_link::Begin;
using crescent::hub_link::Candidate;
using crescent::hub_link::Facts;
using crescent::hub_link::FoundLibrary;
using crescent::hub_link::Job;
using crescent::hub_link::LibraryKind;
using crescent::hub_link::LibraryPlan;
using crescent::hub_link::LocalLibrary;
using crescent::hub_link::MintedDeletionExcludesFolder;
using crescent::hub_link::MintedSubtreeUntouched;
using crescent::hub_link::Phase;
using crescent::hub_link::PlanLibrary;
using crescent::hub_link::State;
using crescent::hub_link::TreeNode;
using crescent::mac_sync::LinkPair;

const char kX[] = "6890ddc9-1111-4111-8111-111111111111";
const char kM[] = "553df126-2222-4222-8222-222222222222";
const char kSpace[] = "6890ddc9-1111-4111-8111-111111111111_aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee";
const char kFolder[] = "Profile 2";

TreeNode Node(const std::string& id, const std::string& type, const std::string& parent, const std::string& name = std::string()) {
  TreeNode node;
  node.id = id;
  node.type = type;
  node.parent = parent;
  node.pos = id;
  node.name = name;
  return node;
}

std::map<std::string, TreeNode> LiveX() {
  std::map<std::string, TreeNode> tree;
  tree[kX] = Node(kX, "profile", "root", "SB");
  tree[kSpace] = Node(kSpace, "space", kX, "Work");
  tree[std::string(kSpace) + "b"] = Node(std::string(kSpace) + "b", "space", kX, "Fun");
  return tree;
}

Facts ReadyRepair() {
  Facts facts;
  facts.folder_exists = true;
  facts.id_known = true;
  facts.pins_known = true;
  facts.current_id = kM;
  facts.remote_live = true;
  facts.minted_untouched = true;
  facts.collected = true;
  return facts;
}

std::vector<Action> Run(Job job) {
  std::vector<Action> actions;
  for (int i = 0; i < 10; ++i) {
    const Action action = crescent::hub_link::Next(job, true, true);
    if (action == Action::kNone) break;
    if (action != Action::kForgetMinted && action != Action::kFinishForget) Check(!crescent::hub_link::MayPublish(job.phase), "the folder is not published before the link step");
    job = crescent::hub_link::Advance(job, action, true, true);
    actions.push_back(action);
  }
  return actions;
}

void OrderAndHome() {
  Check(std::string(crescent::hub_link::kMadeUpHomePrefix) == "home-" && crescent::hub_link::MadeUpHomeId(kX) == crescent::phone_sync::MadeUpHomeId(kX),
        "the made-up Home's id is the collector's");
  Job job;
  job.folder = kFolder;
  job.remote = kX;
  job.minted = kM;
  job.previous_id = kM;
  const std::vector<Action> actions = Run(job);
  Check(actions == std::vector<Action>({Action::kHold, Action::kSetPref, Action::kPlanLibrary, Action::kWriteLibrary, Action::kSeed, Action::kLink, Action::kForgetMinted, Action::kFinishForget}),
        "hold, then the id, then the ids to be written on record, then the library, then the record, then publish, then the minted id is recorded as gone, and only then forgotten for good");
  Job at = job;
  for (Action action : actions) {
    if (action == Action::kLink) break;
    Check(!crescent::hub_link::MayPublish(at.phase), "no publish before the link step");
    if (at.phase == Phase::kWritten) {
      // The record is read to seed it, so it is here that an unreadable one waits: nothing moves on, and the folder stays held.
      Check(crescent::hub_link::Next(at, true, false) == Action::kNone && crescent::hub_link::Advance(at, Action::kSeed, true, false).phase == Phase::kWritten && !crescent::hub_link::MayPublish(at.phase),
            "an unreadable record waits, and stays held");
      Check(crescent::hub_link::Next(at, true, true) == Action::kSeed, "and a readable one is seeded");
    }
    at = crescent::hub_link::Advance(at, action, true, true);
  }
  Check(at.phase == Phase::kSeeded && !crescent::hub_link::MayPublish(at.phase), "seeded, and still held");
  Check(crescent::hub_link::Next(at, true, false) == Action::kLink, "once the record is seeded the link step does not read it again");
  at = crescent::hub_link::Advance(at, Action::kLink, true, true);
  Check(crescent::hub_link::MayPublish(at.phase) && at.phase == Phase::kLinked, "the link step is what lets it publish");

  const std::map<std::string, TreeNode> tree = LiveX();
  const LibraryPlan plan = PlanLibrary(kX, tree);
  Check(plan.ok && plan.spaces == 2 && plan.folders == 0 && plan.skipped == 0, "both Spaces, and no made-up Home");
  const std::string home = crescent::hub_link::MadeUpHomeId(kX);
  Check(std::none_of(plan.nodes.begin(), plan.nodes.end(), [&](const crescent::hub_link::LibraryNode& node) { return node.hub_id == home; }),
        "a Home the Hub does not have is not one of the nodes");
  std::map<std::string, TreeNode> only_home = tree;
  only_home.erase(kSpace);
  only_home.erase(std::string(kSpace) + "b");
  only_home[home] = Node(home, "space", kX, "Home");
  const LibraryPlan pristine = PlanLibrary(kX, only_home);
  Check(pristine.ok && pristine.spaces == 0 && pristine.nodes.empty() && pristine.bindings.empty(), "a pristine Home (named Home, no icon, nothing in it) is neither bound nor made a Space");
  // One somebody renamed, gave an icon, or put a pin, a folder, a Today row or an Archive row in is a Space like any other, and is bound.
  auto claimed = [&](const char* what, const std::function<void(std::map<std::string, TreeNode>*)>& change) {
    std::map<std::string, TreeNode> t = only_home;
    change(&t);
    const LibraryPlan p = PlanLibrary(kX, t);
    Check(p.ok && p.spaces == 1 && p.nodes.front().hub_id == home && !p.bindings.empty(), what);
  };
  claimed("a renamed Home is bound", [&](auto* t) { t->at(home).name = "Reading"; });
  claimed("a Home with an icon is bound", [&](auto* t) { t->at(home).icon = "star"; });
  claimed("a Home with a pin is bound", [&](auto* t) { t->insert_or_assign("pin1", Node("pin1", "pin", home)); });
  claimed("a Home with a Today row is bound", [&](auto* t) { t->insert_or_assign("tab1", Node("tab1", "tab", "today:" + home)); });
  claimed("a Home with an Archive row is bound", [&](auto* t) { t->insert_or_assign("row1", Node("row1", "tab", "archive:" + home)); });
  const LibraryPlan again = PlanLibrary(kX, tree);
  Check(again == plan, "the same tree plans the same library");
  std::map<std::string, TreeNode> with_folder = tree;
  with_folder["fold"] = Node("fold", "folder", kSpace, "Notes");
  const LibraryPlan nested = PlanLibrary(kX, with_folder);
  const auto folder = std::find_if(nested.nodes.begin(), nested.nodes.end(), [](const crescent::hub_link::LibraryNode& node) { return node.type == "folder"; });
  Check(nested.ok && nested.folders == 1 && folder != nested.nodes.end() && folder->parent_raw.empty() && folder->space_raw == "aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee",
        "a folder at the top of a Space keeps that Space, and no folder parent");
}

void Guards() {
  const Candidate repair{kFolder, kX, kM};
  Check(Begin(repair, ReadyRepair(), State()).has_value(), "every guard holds: the repair starts");
  Facts facts = ReadyRepair();
  facts.folder_exists = false;
  Check(!Begin(repair, facts, State()), "no folder: nothing");
  facts = ReadyRepair();
  facts.current_id = kX;
  Check(!Begin(repair, facts, State()), "the folder already holds the Hub Profile's id: not a minted copy");
  facts = ReadyRepair();
  facts.remote_live = false;
  Check(!Begin(repair, facts, State()), "the Hub Profile is not live: nothing");
  facts = ReadyRepair();
  facts.remote_taken = true;
  Check(!Begin(repair, facts, State()), "another folder holds the Hub Profile: nothing");
  facts = ReadyRepair();
  facts.pins = 1;
  Check(!Begin(repair, facts, State()), "a local pin: nothing");
  facts = ReadyRepair();
  facts.spaces = 1;
  Check(!Begin(repair, facts, State()), "a local Space: nothing");
  facts = ReadyRepair();
  facts.folders = 1;
  Check(!Begin(repair, facts, State()), "a local folder: nothing");
  facts = ReadyRepair();
  facts.minted_untouched = false;
  Check(!Begin(repair, facts, State()), "the minted tree was touched: nothing");
  facts = ReadyRepair();
  facts.collected = false;
  Check(!Begin(repair, facts, State()), "the folder is not the one published under the minted id: nothing");
  facts = ReadyRepair();
  facts.id_known = false;
  Check(!Begin(repair, facts, State()), "an id that cannot be read: nothing");
  facts = ReadyRepair();
  facts.pins_known = false;
  Check(!Begin(repair, facts, State()), "a pin count that failed is not zero: no begin");
  Check(!Begin(Candidate{kFolder, kX, ""}, [&] { Facts pending = facts; pending.current_id.clear(); return pending; }(), State()), "a pending link does not begin on a pin count that failed either");
  facts = ReadyRepair();
  facts.imports = 3;
  Check(!Begin(repair, facts, State()), "pages an import brought and has not made pins yet: not empty");

  std::map<std::string, TreeNode> tree;
  tree[kM] = Node(kM, "profile", "root", "SB");
  tree[crescent::hub_link::MadeUpHomeId(kM)] = Node(crescent::hub_link::MadeUpHomeId(kM), "space", kM, "Home");
  Check(MintedSubtreeUntouched(kM, tree), "a made-up Home alone is untouched");
  tree["pin"] = Node("pin", "pin", crescent::hub_link::MadeUpHomeId(kM));
  Check(!MintedSubtreeUntouched(kM, tree), "a pin: touched");
  tree.erase("pin");
  tree["folder"] = Node("folder", "folder", crescent::hub_link::MadeUpHomeId(kM), "Notes");
  Check(!MintedSubtreeUntouched(kM, tree), "a folder: touched");
  tree.erase("folder");
  tree["today"] = Node("today", "tab", "today:" + crescent::hub_link::MadeUpHomeId(kM));
  Check(!MintedSubtreeUntouched(kM, tree), "a Today tab: touched");
  tree.erase("today");
  tree["phone"] = Node("phone", "pin", crescent::hub_link::MadeUpHomeId(kM));
  tree["phone"].held_device = "iphone";
  Check(!MintedSubtreeUntouched(kM, tree), "a phone's pin: touched");
  tree.erase("phone");
  tree["other"] = Node("other-space", "space", kM, "Work");
  Check(!MintedSubtreeUntouched(kM, tree), "a second Space: touched");

  Candidate pending{kFolder, kX, ""};
  Facts empty = ReadyRepair();
  empty.current_id.clear();
  empty.minted_untouched = false;
  empty.collected = false;
  Check(Begin(pending, empty, State()).has_value(), "a pending folder with no id of its own, and an empty library, links");
  empty.current_id = kM;
  Check(!Begin(pending, empty, State()), "a pending folder that already holds a minted id is not linked by this path");
  empty.spaces = 2;
  empty.current_id.clear();
  Check(!Begin(pending, empty, State()), "a pending folder that already has a library stays held");
}

// The write is recorded before it is made. A crash after the registry is on disk and before the job advances resumes at kWriting and finishes the write; it is never rolled back to the minted id.
void CrashMidWrite() {
  const std::map<std::string, TreeNode> tree = [] {
    std::map<std::string, TreeNode> out = LiveX();
    out["fold"] = Node("fold", "folder", kSpace, "Notes");
    return out;
  }();
  const LibraryPlan plan = PlanLibrary(kX, tree);
  Check(plan.ok && plan.spaces == 2 && plan.folders == 1, "a plan of two Spaces and a folder");
  Job job;
  job.folder = kFolder;
  job.remote = kX;
  job.minted = kM;
  job.previous_id = kM;
  job.phase = Phase::kPref;
  Check(crescent::hub_link::Next(job, true, true) == Action::kPlanLibrary, "at the id, the ids to be written are recorded first");
  Job writing = crescent::hub_link::Advance(job, Action::kPlanLibrary, true, true);
  Check(writing.phase == Phase::kWriting && writing.planned_spaces.empty(), "recording is a step of its own: the ids are not on the job yet");
  Check(crescent::hub_link::RecordPlan(&writing, plan) && writing.planned_spaces.size() == 2 && writing.planned_folders.size() == 1, "the ids of every Space and folder to be written are recorded");
  Check(!crescent::hub_link::RecordPlan(&writing, plan), "recording the same plan again changes nothing");
  Check(!crescent::hub_link::MayPublish(writing.phase), "recorded and still held");

  // The state file carries the ids, so the next run knows what it wrote.
  base::ScopedTempDir temp;
  Check(temp.CreateUniqueTempDir(), "a temp dir for the state");
  Check(crescent::hub_link::WriteState(temp.GetPath(), State{{writing}}) && crescent::hub_link::ReadState(temp.GetPath())->jobs[0] == writing, "the recorded ids survive the state file");
  const Job resumed = crescent::hub_link::ReadState(temp.GetPath())->jobs[0];

  // The registry was written (Spaces and the folder), the state was not advanced, the process died.
  FoundLibrary found;
  found.pins_known = true;
  for (const crescent::hub_link::LibraryNode& node : plan.nodes) (node.type == "space" ? found.spaces : found.folders).insert(node.raw);
  Check(crescent::hub_link::ClassifyLibrary(resumed, found) == LibraryKind::kOurs, "the whole plan on disk is ours");
  Check(crescent::hub_link::Next(resumed, true, true) == Action::kWriteLibrary, "it resumes at the write");
  Check(crescent::hub_link::Advance(resumed, Action::kWriteLibrary, true, true).phase == Phase::kWritten, "and completes");
  Check(crescent::hub_link::Next(resumed, false, true) == Action::kNone && !crescent::hub_link::MayPublish(resumed.phase),
        "with the Hub Profile gone meanwhile it is not rolled back to the minted id, and stays held");
  FoundLibrary part = found;
  part.folders.clear();
  Check(crescent::hub_link::ClassifyLibrary(resumed, part) == LibraryKind::kOurs, "the Spaces without the folder (a cut-short write) are ours too");
  part = found;
  part.spaces.erase(part.spaces.begin());
  Check(crescent::hub_link::ClassifyLibrary(resumed, part) == LibraryKind::kOurs, "a subset of the plan is ours");
  Check(crescent::hub_link::ClassifyLibrary(resumed, FoundLibrary{{}, {}, true, 0, 0}) == LibraryKind::kEmpty, "an empty library with the pins known to be none is empty: the write is made");
  // A library the plan did not produce.
  FoundLibrary other;
  other.pins_known = true;
  other.spaces.insert("11111111-1111-4111-8111-111111111111");
  Check(crescent::hub_link::ClassifyLibrary(resumed, other) == LibraryKind::kForeign, "a Space the plan did not name: foreign, rolled back");
  Check(crescent::hub_link::ClassifyLibrary(job, found) == LibraryKind::kForeign, "before anything is recorded, any library is foreign");
  FoundLibrary mixed = found;
  mixed.spaces.insert("11111111-1111-4111-8111-111111111111");
  Check(crescent::hub_link::ClassifyLibrary(resumed, mixed) == LibraryKind::kMixed, "the plan's ids with another: stays held, never rolled back");
  FoundLibrary pinned;
  pinned.pins_known = true;
  pinned.pins = 2;
  Check(crescent::hub_link::ClassifyLibrary(resumed, pinned) == LibraryKind::kForeign, "no Space, but pins: something is there");
  // After a second plan that names more than the first (the Hub changed in between), the record grows before anything is written.
  std::map<std::string, TreeNode> more = tree;
  more[std::string(kSpace) + "c"] = Node(std::string(kSpace) + "c", "space", kX, "Extra");
  const LibraryPlan bigger = PlanLibrary(kX, more);
  Job grown = resumed;
  Check(crescent::hub_link::RecordPlan(&grown, bigger) && grown.planned_spaces.size() == 3, "a plan that names more is recorded before it is written");
}

// A pin count that failed is not zero, and a folder that is not loaded counts its pins from what is on disk.
void UnknownPins() {
  FoundLibrary unknown;
  Job job;
  job.phase = Phase::kPref;
  Check(crescent::hub_link::ClassifyLibrary(job, unknown) == LibraryKind::kUnknown, "no Space or folder and no pin count: unknown, treated as a library that appeared");
  Facts facts = ReadyRepair();
  facts.pins_known = false;
  Check(!crescent::hub_link::LibraryEmpty(facts), "a failed pin count is not an empty library");
  facts.pins_known = true;
  Check(crescent::hub_link::LibraryEmpty(facts), "a known zero is");

  base::ScopedTempDir temp;
  Check(temp.CreateUniqueTempDir(), "a temp dir for the folders");
  const base::FilePath never_opened = temp.GetPath().AppendASCII("Profile 3");
  Check(base::CreateDirectory(never_opened) && !crescent::hub_link::SessionMayHoldPins(never_opened), "a folder that never had a window has no pins that could be on disk");
  const base::FilePath opened = temp.GetPath().AppendASCII("Profile 4");
  Check(base::CreateDirectory(opened.AppendASCII("Sessions")) && !crescent::hub_link::SessionMayHoldPins(opened), "an empty Sessions folder holds none");
  Check(base::WriteFile(opened.AppendASCII("Sessions").AppendASCII("Session_13370000000000000"), "x") && crescent::hub_link::SessionMayHoldPins(opened),
        "a session file may hold retained pins that cannot be read without a window: not empty");
  const base::FilePath old_style = temp.GetPath().AppendASCII("Profile 5");
  Check(base::CreateDirectory(old_style) && base::WriteFile(old_style.AppendASCII("Current Session"), "x") && crescent::hub_link::SessionMayHoldPins(old_style), "the older session file counts too");
  Facts unloaded = ReadyRepair();
  unloaded.pins_known = !crescent::hub_link::SessionMayHoldPins(opened);
  Check(!Begin(Candidate{kFolder, kX, kM}, unloaded, State()), "an unloaded folder with a session on disk does not begin");
  unloaded.pins_known = !crescent::hub_link::SessionMayHoldPins(never_opened);
  Check(Begin(Candidate{kFolder, kX, kM}, unloaded, State()).has_value(), "one that never had a window does");
}

// Folders under a Favorites list or the Archive, and under a folder that is not in the tree, cannot be placed: they are skipped, and the rest of the plan goes ahead.
void UnplaceableFolders() {
  std::map<std::string, TreeNode> tree = LiveX();
  tree["good"] = Node("good", "folder", kSpace, "Notes");
  tree["under-good"] = Node("under-good", "folder", "good", "Deeper");
  tree["fav"] = Node("fav", "folder", std::string("fav:") + kX, "Favs");
  tree["under-fav"] = Node("under-fav", "folder", "fav", "Below favs");
  tree["arch"] = Node("arch", "folder", std::string("archive:") + kX, "Old");
  tree["lost"] = Node("lost", "folder", kX, "Lost");  // its parent is the Profile, not a Space or a folder
  const LibraryPlan plan = PlanLibrary(kX, tree);
  Check(plan.ok, "the plan still succeeds");
  Check(plan.spaces == 2 && plan.folders == 2 && plan.skipped == 4, "two Spaces, the folder and the one in it; the four that cannot be placed are skipped and counted");
  const auto has = [&](const std::string& id) { return std::any_of(plan.nodes.begin(), plan.nodes.end(), [&](const crescent::hub_link::LibraryNode& node) { return node.hub_id == id; }); };
  Check(has("good") && has("under-good") && !has("fav") && !has("under-fav") && !has("arch") && !has("lost"), "only the placed folders are written");
  const LibraryPlan same = PlanLibrary(kX, tree);
  Check(same == plan, "the same tree plans the same");
}

// The minted id is looked at again before it is forgotten.
void ForgetRechecked() {
  Job job;
  job.folder = kFolder;
  job.remote = kX;
  job.minted = kM;
  job.previous_id = kM;
  job.phase = Phase::kLinked;
  const std::string home = crescent::hub_link::MadeUpHomeId(kM);
  std::map<std::string, TreeNode> tree;
  tree[kM] = Node(kM, "profile", "root", "SB");
  tree[home] = Node(home, "space", kM, "Home");
  Check(crescent::hub_link::Next(job, true, true) == Action::kForgetMinted, "linked: the minted id is next");
  Check(crescent::hub_link::MintedAction(job, tree) == Action::kForgetMinted, "still just the made-up Home: forget it");
  std::map<std::string, TreeNode> gone;
  Check(crescent::hub_link::MintedAction(job, gone) == Action::kForgetMinted, "a minted id the Hub no longer has has nothing to keep");
  tree["pin"] = Node("pin", "pin", home);
  Check(crescent::hub_link::MintedAction(job, tree) == Action::kKeepMinted, "a pin added since: keep the minted id");
  const Job kept = crescent::hub_link::Advance(job, Action::kKeepMinted, true, true);
  Check(kept.phase == Phase::kMintedKept && kept.remote == kX && crescent::hub_link::MayPublish(kept.phase), "the job ends done-with-M-kept, and the folder stays linked to the Hub Profile");
  Check(crescent::hub_link::Next(kept, true, true) == Action::kNone && crescent::hub_link::Next(kept, false, false) == Action::kNone, "and it is never tried again");
  Check(crescent::hub_link::HeldByState(State{{kept}}).empty(), "the kept job holds nothing");
  Check(crescent::hub_link::Advance(kept, Action::kForgetMinted, true, true) == kept, "a kept id is not forgotten later");
  const std::optional<State> back = crescent::hub_link::ParseState(crescent::hub_link::SerializeState(State{{kept}}));
  Check(back && back->jobs.size() == 1 && back->jobs[0] == kept, "the finished job round-trips");
  Check(!Begin(Candidate{kFolder, kX, kM}, ReadyRepair(), State{{kept}}), "a finished one is not begun again");
  tree.erase("pin");
  tree["folder"] = Node("folder", "folder", home, "Notes");
  Check(crescent::hub_link::MintedAction(job, tree) == Action::kKeepMinted, "a folder added since: keep");
  tree.erase("folder");
  tree["today"] = Node("today", "tab", "today:" + home);
  Check(crescent::hub_link::MintedAction(job, tree) == Action::kKeepMinted, "a Today tab added since: keep");
  Job pending = job;
  pending.minted.clear();
  Check(crescent::hub_link::MintedAction(pending, tree) == Action::kNone, "a pending link has no minted id");
}

void CrashAndDeletion() {
  Job job;
  job.folder = kFolder;
  job.remote = kX;
  job.minted = kM;
  job.previous_id = kM;
  job.phase = Phase::kPref;
  Check(crescent::hub_link::Next(job, false, true) == Action::kRollback, "the Hub Profile gone before the library is written: roll back");
  job.phase = Phase::kWritten;
  Check(crescent::hub_link::Next(job, false, true) == Action::kNone && !crescent::hub_link::MayPublish(job.phase),
        "the Hub Profile gone after the library is written: stay held, do not publish");
  job.phase = Phase::kWritten;
  const std::string text = crescent::hub_link::SerializeState(State{{job}});
  const std::optional<State> back = crescent::hub_link::ParseState(text);
  Check(back && back->jobs.size() == 1 && back->jobs[0] == job, "the state file round-trips");
  Check(crescent::hub_link::Next(back->jobs[0], true, true) == Action::kSeed, "a crash after the library resumes at the record, not at the start");
  Check(!crescent::hub_link::ParseState("{\"v\":1}") && !crescent::hub_link::ParseState("nope"), "a damaged state is not guessed");
  Check(crescent::hub_link::ParseState("")->jobs.empty(), "no file yet is an empty state");

  base::ScopedTempDir temp;
  Check(temp.CreateUniqueTempDir(), "a temp dir");
  const base::FilePath hub = temp.GetPath().AppendASCII("Crescent Sync");
  Check(crescent::hub_link::WriteState(hub, *back) && crescent::hub_link::ReadState(hub) == back, "the file is what was written");
  Check(crescent::hub_link::WriteState(hub, *back) && crescent::hub_link::ReadState(hub) == back, "writing it again leaves the same");
  Job done = crescent::hub_link::Advance(back->jobs[0], Action::kSeed, true, true);
  done = crescent::hub_link::Advance(done, Action::kLink, true, true);
  done = crescent::hub_link::Advance(done, Action::kForgetMinted, true, true);
  Check(done.phase == Phase::kMintedGone && crescent::hub_link::Next(done, true, true) == Action::kFinishForget, "the minted id is recorded as gone first, and the record has still to forget it");
  done = crescent::hub_link::Advance(done, Action::kFinishForget, true, true);
  Check(done.phase == Phase::kMintedForgotten && crescent::hub_link::Next(done, true, true) == Action::kNone, "finished, and a repeat does nothing");
  State finished{{done}};
  Check(!Begin(Candidate{kFolder, kX, kM}, ReadyRepair(), finished), "a second look at a finished repair does not start it again");

  Check(!MintedDeletionExcludesFolder(kX, kM, true) && MintedDeletionExcludesFolder(kM, kM, true),
        "once the folder holds the Hub Profile's id, deleting the minted id does not exclude it");
  std::map<std::string, std::set<std::string>> claims;
  claims[kX].insert(kFolder);
  Check(crescent::mac_sync::FoldersHoldingDeletedIds({kM}, claims).empty(), "the deleted-id list does not name the folder");
  claims.clear();
  claims[kM].insert(kFolder);
  Check(crescent::mac_sync::FoldersHoldingDeletedIds({kM}, claims).count(kFolder) == 1, "it would, while the folder still held the minted id");
  crescent::DeletedProfile listed;
  listed.id = kM;
  listed.folder = kFolder;
  std::map<std::string, std::string> profiles{{kX, kFolder}};
  Check(crescent::LinkOf(listed, true, profiles) == crescent::FolderLink::kUnlinked &&
            crescent::ExistenceOf(listed, true, std::string(kX), crescent::FolderLink::kUnlinked) == crescent::Existence::kGone,
        "profiles.json names the Hub Profile, so the minted id is gone and the folder is not it");
  Check(crescent::ExistenceOf(listed, true, std::string(kM), crescent::FolderLink::kLinked) == crescent::Existence::kStillThere,
        "the pref is changed before the minted id is deleted: still holding it would read as still there");

  const LocalLibrary library = crescent::hub_link::ReadLocalLibrary(
      "{\"crescent\":{\"profile_id\":\"" + std::string(kM) + "\",\"workspace_registry\":{\"version\":1,\"spaces\":[{\"id\":\"a\",\"name\":\"Home\"}]}}}");
  Check(library.known && library.id == kM && library.spaces == 1 && library.folders == 0, "the Preferences file's id and Spaces");
  Check(!crescent::hub_link::ReadLocalLibrary("not json").known, "a file that is not Preferences is not a library");
  const LocalLibrary imported = crescent::hub_link::ReadLocalLibrary("{\"crescent\":{\"imported_library\":{\"version\":1,\"nodes\":[{\"id\":\"a\"},{\"id\":\"b\"}]}}}");
  Check(imported.known && imported.imports == 2 && crescent::hub_link::ReadLocalLibrary("{\"crescent\":{\"imported_library\":{\"version\":1}}}").imports == 0, "an import's pages not yet pins are counted from Preferences");
  const std::vector<LinkPair> pairs = crescent::hub_link::UniquePairs({{kFolder, kX}, {"Profile 3", kM}, {kFolder, kX}, {kFolder, kM}});
  Check(pairs.size() == 1 && pairs[0].folder == "Profile 3", "a folder recorded under two ids is skipped; the same pair twice is one");
}


// ---- Second review ----

namespace csync = ::crescent::sync;

const char kHubMeta[] = "{\"icon\":\"\xF0\x9F\x92\xB0\",\"name\":\"SB\",\"theme\":\"blue\"}";  // X as another computer published it: a name, an emoji, a theme

size_t CountOps(const csync::PublishPlan& plan, const std::string& op, const std::string& id) {
  size_t found = 0;
  for (const csync::Json& command : plan.commands) {
    const csync::Json* ops = command.Get("ops");
    if (!ops) continue;
    for (const csync::Json& one : ops->items()) {
      const csync::Json* name = one.Get("op");
      const csync::Json* target = one.Get("id");
      if (name && name->is_string() && name->as_string() == op && target && target->is_string() && target->as_string() == id) ++found;
    }
  }
  return found;
}

// 1. The first send after a link sends no change of X's name, emoji or theme. The Hub's collector lists the folder under its own name and no emoji or theme, and the seeded entry has the Hub's text.
void FirstSendSendsNoMeta() {
  csync::PublishSnapshot snapshot;
  snapshot.covered = {kX};
  csync::PublishNode profile;
  profile.id = kX;
  profile.type = "profile";
  profile.parent = "root";
  profile.name = "SB";  // what the Hub's collector calls the folder: its own name, no emoji, no theme
  snapshot.nodes.push_back(profile);
  csync::PublishNode space;
  space.id = kSpace;
  space.type = "space";
  space.parent = kX;
  space.name = "Work";
  snapshot.nodes.push_back(space);
  std::map<std::string, csync::HubNode> hub;
  hub[kX] = csync::HubNode{"profile", "root", "m", kHubMeta, ""};
  hub[kSpace] = csync::HubNode{"space", kX, "n", "{\"name\":\"Work\"}", ""};

  const csync::LinkResult seeded = csync::LinkBaseline("", kX, snapshot, hub);
  Check(seeded.error.empty() && seeded.changed, "the link seeds the record");
  const csync::PublishPlan plain = csync::PlanPublish(snapshot, csync::Published::Parse(seeded.record), "suffix1", nullptr, &hub);
  Check(CountOps(plain, "node.setMeta", kX) == 1, "WITHOUT the mark the first send would write the folder's text over X's (the failure this guards)");

  const std::string adopted = crescent::hub_link::AdoptProfileText(seeded.record, kX);
  Check(adopted != seeded.record && csync::Published::Parse(adopted).entries.at(kX).adopt == 1, "X's entry is marked as taken from the Hub");
  Check(crescent::hub_link::AdoptProfileText(adopted, kX) == adopted, "marking it again changes nothing");
  Check(crescent::hub_link::AdoptProfileText(seeded.record, kM) == seeded.record, "an id the record does not have is not marked");
  const csync::PublishPlan first = csync::PlanPublish(snapshot, csync::Published::Parse(adopted), "suffix1", nullptr, &hub);
  Check(CountOps(first, "node.setMeta", kX) == 0, "THE FIRST SEND AFTER A LINK SENDS NO META CHANGE FOR X");
  Check(first.ops == 0, "and nothing else either: the Spaces were seeded as the folder has them");
  const csync::PublishPlan second = csync::PlanPublish(snapshot, first.after, "suffix1", nullptr, &hub);
  Check(CountOps(second, "node.setMeta", kX) == 0 && second.ops == 0, "nor does the one after it");
  // Once the folder has been given X's name and emoji (the write step) the same holds, whatever the theme: the Hub's collector never has one.
  snapshot.nodes[0].icon = "\xF0\x9F\x92\xB0";
  const csync::PublishPlan with_text = csync::PlanPublish(snapshot, csync::Published::Parse(adopted), "suffix1", nullptr, &hub);
  Check(CountOps(with_text, "node.setMeta", kX) == 0, "with X's name and emoji written into the folder, still none");
  snapshot.nodes[0].icon.clear();
  // A rename made on this computer later is sent as the name alone, over the Hub's emoji and theme.
  snapshot.nodes[0].name = "SB renamed";
  const csync::PublishPlan renamed = csync::PlanPublish(snapshot, first.after, "suffix1", nullptr, &hub);
  std::string text;
  for (const csync::Json& command : renamed.commands) text += csync::CanonicalJson(command);
  Check(CountOps(renamed, "node.setMeta", kX) == 1 && text.find("SB renamed") != std::string::npos && text.find("\"theme\":\"blue\"") != std::string::npos,
        "a rename made later is sent, and keeps the Hub's theme");
  // An entry that already has a form of the browser's is not marked again.
  csync::Published has_form = csync::Published::Parse(seeded.record);
  has_form.entries[kX].seen_meta = "{\"name\":\"SB\"}";
  const std::string has_form_text = has_form.Serialize();
  Check(crescent::hub_link::AdoptProfileText(has_form_text, kX) == has_form_text, "an entry that has the browser's form already is left alone");

  const crescent::hub_link::ProfileText text_to_write = crescent::hub_link::TextToWrite(kHubMeta);
  Check(text_to_write.name == "SB" && text_to_write.icon == "\xF0\x9F\x92\xB0", "the write step gives the folder X's name and emoji");
  Check(crescent::hub_link::TextToWrite("{\"name\":\" padded\"}").name.empty() && crescent::hub_link::TextToWrite("not json").name.empty(), "a name the registry would not keep, or no text, writes nothing");
}

// 1b. Follow-up: a rename on either side after the write step still syncs. The seed gives X's entry the browser's form of the Hub's text, read from the folder (SeedBrowserText), not the plain mark that
// leaves the form to the first plan that settles X.
// BEGIN-FOLLOW-UP
const char kFolderIcon[] = "\xF0\x9F\x92\xB0";
const char kHubMetaRenamed[] = "{\"icon\":\"\xF0\x9F\x92\xB0\",\"name\":\"Phone name\",\"theme\":\"blue\"}";  // a phone renamed X after the write step

// What the Hub's collector lists for the folder: its own name and emoji, no theme.
csync::PublishSnapshot FolderSnapshot(const std::string& name, const std::string& icon) {
  csync::PublishSnapshot snapshot;
  snapshot.covered = {kX};
  csync::PublishNode profile;
  profile.id = kX;
  profile.type = "profile";
  profile.parent = "root";
  profile.name = name;
  profile.icon = icon;
  snapshot.nodes.push_back(profile);
  csync::PublishNode space;
  space.id = kSpace;
  space.type = "space";
  space.parent = kX;
  space.name = "Work";
  snapshot.nodes.push_back(space);
  return snapshot;
}

std::string TextOfCommands(const csync::PublishPlan& plan) {
  std::string text;
  for (const csync::Json& command : plan.commands) text += csync::CanonicalJson(command);
  return text;
}

void SeedKeepsTheBrowsersForm() {
  std::map<std::string, csync::HubNode> hub;
  hub[kX] = csync::HubNode{"profile", "root", "m", kHubMeta, ""};
  hub[kSpace] = csync::HubNode{"space", kX, "n", "{\"name\":\"Work\"}", ""};
  const csync::PublishSnapshot written = FolderSnapshot("SB", kFolderIcon);  // what the write step put into the folder: the Hub's name and emoji
  const csync::LinkResult seeded = csync::LinkBaseline("", kX, written, hub);
  Check(seeded.error.empty() && seeded.changed, "the link seeds the record");

  // The seed: X's entry holds exactly what the folder holds, as the browser's form, and no flag left for a later plan to decide.
  const std::string text = crescent::hub_link::SeedBrowserText(seeded.record, kX, "SB", kFolderIcon);
  const csync::Published record = csync::Published::Parse(text);
  const csync::Published::Entry& entry = record.entries.at(kX);
  Check(entry.adopt == 0 && entry.seen_meta == "{\"icon\":\"\xF0\x9F\x92\xB0\",\"name\":\"SB\"}",
        "X's entry has the folder's name and emoji as the browser's form, and no theme: the Hub's collector has none");
  Check(entry.meta == kHubMeta, "and the Hub's text as what the Hub has");
  Check(crescent::hub_link::SeedBrowserText(text, kX, "SB", kFolderIcon) == text, "seeding again changes nothing");
  Check(crescent::hub_link::SeedBrowserText(seeded.record, kM, "SB", kFolderIcon) == seeded.record, "an id the record does not have is not touched");
  csync::Published named_synced = csync::Published::Parse(seeded.record);
  named_synced.entries[kX].name_synced = true;
  named_synced.entries[kX].seen_meta = "{\"name\":\"Mine\"}";
  const std::string kept = named_synced.Serialize();
  Check(crescent::hub_link::SeedBrowserText(kept, kX, "SB", kFolderIcon) == kept, "an entry that has a form of the browser's already is left alone");

  // 1. The first send after the link emits no meta change for X, whether or not anything settled it first, and not the theme as removed.
  const csync::PublishPlan first = csync::PlanPublish(written, record, "suffix1", nullptr, &hub);
  Check(CountOps(first, "node.setMeta", kX) == 0 && first.ops == 0, "THE FIRST SEND AFTER A LINK EMITS NO META CHANGE FOR X");
  Check(TextOfCommands(first).find("theme") == std::string::npos, "the theme is not sent, as removed or otherwise");
  const csync::PublishPlan second = csync::PlanPublish(written, first.after, "suffix1", nullptr, &hub);
  Check(CountOps(second, "node.setMeta", kX) == 0 && second.ops == 0, "nor does the one after it");

  // 2. A rename made on this computer after the link is sent, even as the very first send (the plain mark took it for the browser's form and never sent it). The Hub's emoji and theme stay.
  const csync::PublishSnapshot renamed = FolderSnapshot("SB renamed", kFolderIcon);
  const csync::PublishPlan sent = csync::PlanPublish(renamed, record, "suffix1", nullptr, &hub);
  const std::string sent_text = TextOfCommands(sent);
  Check(CountOps(sent, "node.setMeta", kX) == 1 && sent_text.find("SB renamed") != std::string::npos && sent_text.find("\"theme\":\"blue\"") != std::string::npos,
        "A RENAME ON THIS COMPUTER AFTER THE LINK IS SENT, over the Hub's emoji and theme");
  const std::string plain = crescent::hub_link::AdoptProfileText(seeded.record, kX);
  Check(CountOps(csync::PlanPublish(renamed, csync::Published::Parse(plain), "suffix1", nullptr, &hub), "node.setMeta", kX) == 0,
        "(with the plain mark the same first send sends nothing: the rename is taken for the form, the failure this guards)");
  const csync::PublishPlan after = csync::PlanPublish(renamed, sent.after, "suffix1", nullptr, &hub);
  Check(CountOps(after, "node.setMeta", kX) == 0 && after.ops == 0, "and it is sent once");
  // The same through a settling plan first, then the rename.
  const csync::PublishPlan later = csync::PlanPublish(renamed, first.after, "suffix1", nullptr, &hub);
  Check(CountOps(later, "node.setMeta", kX) == 1, "a rename made after a send that settled X is sent too");

  // 3. A phone renamed X between the write step and the seed. The host writes the Hub's text again at the seed, so the form is the new name, which is the Hub's: nothing is sent, and the folder
  // has the phone's name. (Seeded from the old folder text, the form would be the old name and the Hub's new one would never reach it.)
  std::map<std::string, csync::HubNode> renamed_hub = hub;
  renamed_hub[kX].meta = kHubMetaRenamed;
  const crescent::hub_link::ProfileText now_written = crescent::hub_link::TextToWrite(kHubMetaRenamed);
  Check(now_written.name == "Phone name" && now_written.icon == kFolderIcon, "the seed gives the folder the Hub's text as it is now");
  const csync::PublishSnapshot folder_now = FolderSnapshot(now_written.name, now_written.icon);
  const csync::LinkResult reseeded = csync::LinkBaseline("", kX, folder_now, renamed_hub);
  const csync::Published phone = csync::Published::Parse(crescent::hub_link::SeedBrowserText(reseeded.record, kX, now_written.name, now_written.icon));
  Check(phone.entries.at(kX).meta == kHubMetaRenamed && phone.entries.at(kX).seen_meta == "{\"icon\":\"\xF0\x9F\x92\xB0\",\"name\":\"Phone name\"}",
        "the entry has the phone's name as the Hub's text and as the folder's form");
  const csync::PublishPlan phone_first = csync::PlanPublish(folder_now, phone, "suffix1", nullptr, &renamed_hub);
  Check(CountOps(phone_first, "node.setMeta", kX) == 0 && phone_first.ops == 0, "and the first send puts nothing over the phone's name");
  const csync::Published stale = csync::Published::Parse(crescent::hub_link::SeedBrowserText(reseeded.record, kX, "SB", kFolderIcon));
  Check(stale.entries.at(kX).seen_meta.find("\"SB\"") != std::string::npos && stale.entries.at(kX).meta.find("Phone name") != std::string::npos,
        "(the old folder text taken as the form, with the phone's name as the Hub's: the two the failure was made of)");
  // A name that is blank or an emoji the folder cannot hold is the folder's own form, whatever it is.
  const csync::Published bare = csync::Published::Parse(crescent::hub_link::SeedBrowserText(seeded.record, kX, "SB", ""));
  Check(bare.entries.at(kX).adopt == 0 && bare.entries.at(kX).seen_meta == "{\"name\":\"SB\"}", "no emoji written: the form is the name alone");
  const csync::PublishPlan bare_first = csync::PlanPublish(FolderSnapshot("SB", ""), bare, "suffix1", nullptr, &hub);
  Check(CountOps(bare_first, "node.setMeta", kX) == 0, "and the first send puts nothing over the Hub's emoji");
}
// The Profile node the collector makes of a Profile with this name and emoji (AppendProfile, the collector's own): the form the first send reports.
csync::PublishSnapshot CollectorSnapshot(const std::string& name, const std::string& icon) {
  crescent::phone_sync::CollectedProfile read;
  read.id = kX;
  read.name = name;
  read.emoji = icon;
  csync::PublishSnapshot all;
  crescent::phone_sync::AppendProfile(read, &all);
  std::string shown, shown_icon;
  bool found = false;
  for (const csync::PublishNode& node : all.nodes) {
    if (node.id == kX) {
      shown = node.name;
      shown_icon = node.icon;
      found = true;
    }
  }
  Check(found, "the collector lists the Profile");
  return FolderSnapshot(shown, shown_icon);
}

// The form the seed keeps is the collector's, not a pref the host reads for itself: where the two differ (a name the attributes storage has and the pref does not, after the browser's default-name
// migration, nothing written) the seed made from the pref was a form the first send did not report, and the first send put its name over X's. A blank name is "Profile" in both.
void SeedFormIsTheCollectors() {
  std::map<std::string, csync::HubNode> hub;
  hub[kX] = csync::HubNode{"profile", "root", "m", kHubMeta, ""};
  hub[kSpace] = csync::HubNode{"space", kX, "n", "{\"name\":\"Work\"}", ""};
  const csync::LinkResult seeded = csync::LinkBaseline("", kX, FolderSnapshot("SB", kFolderIcon), hub);
  Check(seeded.error.empty(), "the link seeds the record");

  // The collector reports "Stored name"; a pref the host read for itself said "SB". The seed made from the collector's form sends nothing; the one made from the pref is the failure.
  const std::string reported = "Stored name";
  const csync::PublishSnapshot collected = CollectorSnapshot(reported, kFolderIcon);
  const csync::Published right = csync::Published::Parse(crescent::hub_link::SeedBrowserText(seeded.record, kX, reported, kFolderIcon));
  const csync::PublishPlan first = csync::PlanPublish(collected, right, "suffix1", nullptr, &hub);
  Check(CountOps(first, "node.setMeta", kX) == 0, "A SEED MADE FROM THE COLLECTOR'S FORM LEAVES THE FIRST SEND EMPTY, whatever the folder's pref says");
  Check(right.entries.at(kX).seen_meta == "{\"icon\":\"\xF0\x9F\x92\xB0\",\"name\":\"Stored name\"}", "and the form kept is the collector's name and emoji");
  const csync::Published wrong = csync::Published::Parse(crescent::hub_link::SeedBrowserText(seeded.record, kX, "SB", kFolderIcon));
  Check(CountOps(csync::PlanPublish(collected, wrong, "suffix1", nullptr, &hub), "node.setMeta", kX) == 1,
        "(a seed made from a name the collector does not report: the first send puts the collector's name over X's, the failure this guards)");

  // A name that is only blanks is "Profile" for the collector and for the seed, so the two agree.
  for (const char* blank : {"", " ", "  \t", "\n "}) {
    const std::string seeded_text = crescent::hub_link::SeedBrowserText(seeded.record, kX, blank, kFolderIcon);
    const csync::Published blank_seed = csync::Published::Parse(seeded_text);
    Check(blank_seed.entries.at(kX).seen_meta == "{\"icon\":\"\xF0\x9F\x92\xB0\",\"name\":\"Profile\"}", "a blank name is kept as \"Profile\", the collector's stand-in");
    Check(seeded_text == crescent::hub_link::SeedBrowserText(seeded.record, kX, "Profile", kFolderIcon), "the same as the seed for a Profile called Profile");
    Check(CountOps(csync::PlanPublish(CollectorSnapshot(blank, kFolderIcon), blank_seed, "suffix1", nullptr, &hub), "node.setMeta", kX) == 0, "and the first send for it is empty");
  }
  Check(crescent::phone_sync::ProfileNodeName("  ") == "Profile" && crescent::phone_sync::ProfileNodeName(" A ") == " A ", "one definition of the stand-in");
}
// END-FOLLOW-UP

// 2. The repair does not rest on profiles.json alone.
void RepairTrigger() {
  using crescent::hub_link::CollectedUnderMinted;
  Check(CollectedUnderMinted(kFolder, kM, kM, kFolder, true, false), "profiles.json names the folder for the minted id");
  Check(!CollectedUnderMinted(kFolder, kM, kM, "Profile 9", true, false), "profiles.json names another folder for it");
  Check(CollectedUnderMinted(kFolder, kM, kM, "", true, false), "profiles.json lists nothing for the id: the folder's own id is the minted one, the Hub has it live, nobody else claims it");
  Check(!CollectedUnderMinted(kFolder, kM, kM, "", true, true), "another folder claims the id: no");
  Check(!CollectedUnderMinted(kFolder, kM, kM, "", false, false), "the Hub does not have the minted Profile live: no");
  Check(!CollectedUnderMinted(kFolder, kX, kM, "", true, false), "the folder's own id is not the minted one: no");
  Facts facts = ReadyRepair();
  facts.collected = CollectedUnderMinted(kFolder, kM, kM, "", true, false);
  Check(Begin(Candidate{kFolder, kX, kM}, facts, State()).has_value(), "and the repair begins on that");
}

// 3. A Preferences file that cannot be read blocks nothing but the steps that give a folder an id.
void UnreadableClaims() {
  using crescent::hub_link::ClaimsBlockStep;
  Check(!ClaimsBlockStep(true, Action::kNone), "an unreadable file and nothing to do: nothing is blocked (an ordinary Hub keeps sending)");
  Check(ClaimsBlockStep(true, Action::kHold) && ClaimsBlockStep(true, Action::kSetPref), "a step that would give a folder the Hub Profile's id waits for it");
  for (Action action : {Action::kPlanLibrary, Action::kWriteLibrary, Action::kSeed, Action::kLink, Action::kForgetMinted, Action::kFinishForget, Action::kRollback}) {
    Check(!ClaimsBlockStep(true, action), "a later step does not look at who claims the id");
  }
  Check(!ClaimsBlockStep(false, Action::kHold), "every folder read: nothing waits");
}

// 5. Forgetting the minted id is recorded first and is final once the record has it.
void ForgetIsFinal() {
  const std::string home = crescent::hub_link::MadeUpHomeId(kM);
  std::map<std::string, TreeNode> tree;
  tree[kM] = Node(kM, "profile", "root", "SB");
  tree[home] = Node(home, "space", kM, "Home");

  csync::PublishSnapshot snapshot;
  csync::PublishNode profile;
  profile.id = kM;
  profile.type = "profile";
  profile.parent = "root";
  profile.name = "SB";
  snapshot.nodes.push_back(profile);
  std::map<std::string, csync::HubNode> hub;
  hub[kM] = csync::HubNode{"profile", "root", "m", "{\"name\":\"SB\"}", ""};
  const std::string unmarked = csync::LinkBaseline("", kM, snapshot, hub).record;
  const std::string marked = csync::ForgetDeletedProfile(unmarked, kM, csync::PublishSnapshot()).record;
  Check(marked != unmarked && csync::Published::Parse(marked).entries.at(kM).deleted_profile, "the record's own forget marks the minted Profile as deleted");

  Job job;
  job.folder = kFolder;
  job.remote = kX;
  job.minted = kM;
  job.previous_id = kM;
  job.phase = Phase::kLinked;
  Check(crescent::hub_link::Next(job, true, true) == Action::kForgetMinted, "linked: the id is looked at again, and recorded");
  job = crescent::hub_link::Advance(job, Action::kForgetMinted, true, true);
  Check(job.phase == Phase::kMintedGone && crescent::hub_link::MayPublish(job.phase) && crescent::hub_link::HeldByState(State{{job}}).empty(), "recorded as gone, before anything is deleted; the folder publishes");
  const std::optional<State> back = crescent::hub_link::ParseState(crescent::hub_link::SerializeState(State{{job}}));
  Check(back && back->jobs.size() == 1 && back->jobs[0] == job, "and that is what a crash finds on disk");
  Check(crescent::hub_link::Next(job, true, true) == Action::kFinishForget, "from there the record has to forget it");

  using crescent::hub_link::ForgetStep;
  Check(crescent::hub_link::NextForgetStep(job, tree, unmarked, true, false) == ForgetStep::kRun, "not marked yet: it is deleted and forgotten, once");
  Check(crescent::hub_link::NextForgetStep(job, tree, unmarked, true, true) == ForgetStep::kWait, "asked in this start: it waits for the answer, and is not asked again");
  Check(crescent::hub_link::NextForgetStep(job, tree, unmarked, false, false) == ForgetStep::kWait, "a record that cannot be read waits");
  Check(crescent::hub_link::NextForgetStep(job, tree, marked, true, false) == ForgetStep::kDone, "THE RECORD HAS IT MARKED: done at a start, with nothing run again");
  std::map<std::string, TreeNode> purged;
  Check(crescent::hub_link::NextForgetStep(job, purged, std::string(), true, false) == ForgetStep::kDone, "purged from the Hub: done (running the forget on a purged id would write a mark for it)");
  Check(crescent::hub_link::NextForgetStep(job, purged, unmarked, true, false) == ForgetStep::kDone, "and so with a record that has the entry without the mark");
  Job other = job;
  other.phase = Phase::kLinked;
  Check(crescent::hub_link::NextForgetStep(other, tree, unmarked, true, false) == ForgetStep::kWait, "only a job recorded as gone is looked at");

  // Recorded as gone, and then touched before the deleted list has it: kept, and final.
  const Job kept_after = crescent::hub_link::Advance(job, Action::kKeepMinted, true, true);
  Check(kept_after.phase == Phase::kMintedKept && crescent::hub_link::Next(kept_after, true, true) == Action::kNone, "recorded as gone and then touched before it was deleted: kept, and nothing is tried again");
  const Job done = crescent::hub_link::Advance(job, Action::kFinishForget, true, true);
  Check(done.phase == Phase::kMintedForgotten && crescent::hub_link::MayPublish(done.phase) && crescent::hub_link::Next(done, true, true) == Action::kNone &&
            crescent::hub_link::Next(done, false, false) == Action::kNone,
        "FORGOTTEN IS FINAL: nothing is asked of it again");
  const std::optional<State> final_state = crescent::hub_link::ParseState(crescent::hub_link::SerializeState(State{{done}}));
  Check(final_state && final_state->jobs[0] == done && crescent::hub_link::HeldByState(*final_state).empty(), "it round-trips through the state file and holds nothing");
  Check(!Begin(Candidate{kFolder, kX, kM}, ReadyRepair(), State{{done}}), "and a finished repair is not begun again");
  Check(crescent::hub_link::Advance(done, Action::kForgetMinted, true, true) == done && crescent::hub_link::Advance(done, Action::kFinishForget, true, true) == done, "no step moves it");
}

// 6. A step that was running when the Hub stopped does nothing, and does not make the Hub's folder again; a rollback gives the old id back at every phase.
void StopMidStep() {
  using crescent::hub_link::GateStep;
  using crescent::hub_link::StepGate;
  // The model of the host's flag and generation: a step begins (running, generation 3), the Hub is stopped (the generation goes up and the flag is freed), a late answer comes in.
  uint64_t generation = 3;
  const uint64_t step = generation;
  Check(GateStep(step, generation, true, false) == StepGate::kAct, "the same run, the Hub on: the step goes on");
  Check(GateStep(step, generation, true, true) == StepGate::kResetAndStop, "the Hub is stopping: the step does nothing and frees the flag");
  Check(GateStep(step, generation, false, false) == StepGate::kResetAndStop, "the Hub is gone: the same");
  ++generation;  // the stop finished: the host raises it and frees the flag itself
  Check(GateStep(step, generation, true, false) == StepGate::kDrop && GateStep(step, generation, false, false) == StepGate::kDrop,
        "a late answer after the stop is dropped, whatever the Hub is now, and it does not touch the flag of a step that is not its own");

  Check(!crescent::hub_link::StepStuck(base::Seconds(59)) && crescent::hub_link::StepStuck(base::Seconds(60)), "a step whose answer never came is given up on after a minute");

  base::ScopedTempDir temp;
  Check(temp.CreateUniqueTempDir(), "a temp dir");
  const base::FilePath hub = temp.GetPath().AppendASCII("Crescent Sync");
  Job job;
  job.folder = kFolder;
  job.remote = kX;
  job.phase = Phase::kPref;
  const State state{{job}};
  Check(!crescent::hub_link::WriteStateIfPresent(hub, state) && !base::PathExists(hub), "a late write finds no Hub folder and does not make one");
  Check(base::CreateDirectory(hub) && crescent::hub_link::WriteStateIfPresent(hub, state) && crescent::hub_link::ReadState(hub) == state, "with the folder there it writes");
  Check(base::DeletePathRecursively(hub) && !crescent::hub_link::WriteStateIfPresent(hub, state) && !base::PathExists(hub), "the Hub was moved away: a late step writes nothing and does not bring the folder back");

  // The rollback gives the folder its old id back at every phase, and never leaves it holding the Hub Profile's id with nothing holding it.
  Job minted;
  minted.folder = kFolder;
  minted.remote = kX;
  minted.minted = kM;
  minted.previous_id = kM;
  minted.phase = Phase::kHeld;  // the id was committed, the job was not advanced: a crash here
  Check(crescent::hub_link::Next(minted, false, true) == Action::kRollback, "the Hub Profile went while the job was at kHeld: roll back (it is not simply dropped)");
  const std::optional<std::string> restored = crescent::hub_link::IdAfterRollback(minted, kX);
  Check(restored && *restored == kM, "the folder holds the Hub Profile's id: the minted one goes back");
  Check(!crescent::hub_link::IdAfterRollback(minted, kM), "it still has its own: nothing to put back");
  Job pending = minted;
  pending.minted.clear();
  pending.previous_id.clear();
  const std::optional<std::string> none = crescent::hub_link::IdAfterRollback(pending, kX);
  Check(none && none->empty(), "a pending folder that had no id gets none back (the pref is cleared)");
  pending.previous_id = kX;
  Check(!crescent::hub_link::IdAfterRollback(pending, kX), "one that already held the Hub Profile's id keeps it");
}

// 7. A job at kWritten with a record that cannot be read tries again in half a minute.
void WrittenWaitsForRecord() {
  Job job;
  job.folder = kFolder;
  job.remote = kX;
  job.phase = Phase::kWritten;
  Check(crescent::hub_link::WaitsForRecord(job, true, false), "written, record unreadable: looked at again soon");
  Check(!crescent::hub_link::WaitsForRecord(job, true, true) && !crescent::hub_link::WaitsForRecord(job, false, false), "a readable record, or a Hub Profile that is not live, is not that wait");
  job.phase = Phase::kSeeded;
  Check(!crescent::hub_link::WaitsForRecord(job, true, false), "the link step does not read the record");
}

}  // namespace

int main() {
  OrderAndHome();
  Guards();
  CrashMidWrite();
  UnknownPins();
  UnplaceableFolders();
  ForgetRechecked();
  CrashAndDeletion();
  FirstSendSendsNoMeta();
  SeedKeepsTheBrowsersForm();
  SeedFormIsTheCollectors();
  RepairTrigger();
  UnreadableClaims();
  ForgetIsFinal();
  StopMidStep();
  WrittenWaitsForRecord();
  printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
