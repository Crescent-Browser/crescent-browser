// Copyright 2026 Crescent Authors. MIT License.
// Live Folders that a person's program fills (live-folders.toml, v0.2 step 3, PR 3.8): everything that decides what a folder holds and says, run with no window and no
// program. The runner's results are canned (a ScriptResult is what the runner gives back); the folders, the Spaces and the dismissed list are plain values, as the Profile keeps them.
//
//   * an entry makes its folder once per id, at the top of its Space (named as the entry says, open, with `live_script` and no items): for the Profile it names (or every Profile),
//     with the Space's name matched as links.toml's are; a Space that is not there (or is still a draft) says so and makes nothing, and the folder is made when the Space comes;
//     an entry that waits for a place of this computer makes nothing; a folder the person deleted is not made again until the Space menu's Live Folders asks (the dismissed list);
//   * an answer adds the new items, drops the ones that went, keeps the identity of the ones that stay (with the program's latest title), leaves out an address that the person's
//     own pins hold already, writes when the folder was updated, and an empty answer empties the folder; an item the person closed stays closed while the program lists it;
//   * a run that fails (exit code, time, too much output, text that is not an answer, a program that never started) changes nothing in the folder, tells why in the words the
//     tooltip has, and moves the next try to 5, 10 and 20 minutes after, then to the folder's own interval; one at a time; Refresh Now forces a try;
//   * the mark shows after the first failure of a folder that never loaded and after the third in a row of one that did, goes with the next success, and a folder whose entry
//     is gone (or is for another Profile, or waits for a place) says why it is not updating instead.
#include <stdint.h>
#include <stdio.h>

#include <functional>
#include <initializer_list>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "base/at_exit.h"
#include "base/check_op.h"
#include "base/i18n/icu_util.h"
#include "base/json/values_util.h"
#include "base/time/time.h"
#include "base/uuid.h"
#include "base/values.h"
#include "crescent/folder_registry.h"
#include "crescent/live_folders.h"
#include "crescent/live_script_state.h"
#include "crescent/script_runner.h"
#include "crescent/workspace_registry.h"
#include <native/core/config/live_folders_map.h>
#include <native/core/config/toml.h>

namespace {

namespace config = crescent::config;
using crescent::kLiveItemsKey;
using crescent::kLiveScriptKey;
using crescent::kLiveUpdatedKey;

int g_checks = 0;
int g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}
void CheckText(const std::string& got, const std::string& want, const std::string& what) { Check(got == want, what + ": got \"" + got + "\", want \"" + want + "\""); }

std::string Joined(const std::vector<std::string>& items) {
  std::string out;
  for (const std::string& item : items) out += (out.empty() ? "" : " ") + item;
  return out;
}

// ---- A Profile's Spaces and folders as plain values ----

struct World {
  base::DictValue registry;
  std::map<std::string, std::string> space_ids;  // a Space's name -> its id
  base::DictValue folders;                       // no folder yet
};

World MakeWorld(std::initializer_list<const char*> space_names) {
  World world;
  base::ListValue spaces;
  for (const char* name : space_names) {
    const std::string id = base::Uuid::GenerateRandomV4().AsLowercaseString();
    spaces.Append(base::DictValue().Set("id", id).Set("name", name));
    world.space_ids[name] = id;
  }
  world.registry.Set("version", 1);
  world.registry.Set("spaces", std::move(spaces));
  CHECK(crescent::IsValidWorkspaceRegistry(world.registry));
  return world;
}

void AddSpace(World& world, const char* name, bool draft = false) {
  const std::string id = base::Uuid::GenerateRandomV4().AsLowercaseString();
  base::DictValue record = base::DictValue().Set("id", id).Set("name", name);
  if (draft) record.Set(crescent::kSpaceDraftKey, true);
  world.registry.FindList("spaces")->Append(std::move(record));
  world.space_ids[name] = id;
}

config::LiveFoldersResolved Entries(const std::string& text) {
  const config::ParseResult parsed = config::Parse(text);
  Check(parsed.ok, "the test file parses");
  return config::ResolveLiveFolders(parsed.value);
}

const char kFile[] = R"(
[live.review]
name = "Review"
space = "Work"
run = ["scripts/prs-to-review"]

[live.reading]
name = "Reading"
space = "Home"
profile = "Personal"
run = ["scripts/reading", "--all"]
every = "10m"
max_items = 3

[live.other]
name = "Other"
space = "Work"
profile = "Someone else"
run = ["scripts/other"]

[live.nowhere]
name = "Nowhere"
space = "Gone"
run = ["scripts/nowhere"]
)";

// The record of the folder that entry `entry_id` made.
const base::DictValue* RecordOf(const World& world, const std::string& entry_id) {
  const std::string folder = crescent::FolderOfLiveScript(world.folders, entry_id);
  return folder.empty() ? nullptr : crescent::FindSidebarFolder(world.folders, folder);
}

size_t FolderCount(const World& world) {
  const base::ListValue* list = world.folders.FindList("folders");
  return list ? list->size() : 0;
}

// ---- Making the folders ----

void EntriesMakeTheirFolders() {
  World world = MakeWorld({"Home", "Work"});
  const config::LiveFoldersResolved file = Entries(kFile);
  Check(file.warnings.empty() && file.entries.size() == 4, "the test file has four clean entries");
  bool changed = false;
  const base::ListValue dismissed;
  const crescent::LiveFoldersEnsured ensured = crescent::EnsureLiveScriptFolders(file.entries, "Personal", dismissed, world.registry, world.folders, &changed);
  Check(changed, "folders were made");
  CheckText(Joined(ensured.made), "review reading", "the entries for the Profile (Someone else's is not) that have their Space make a folder, in the file's order");
  Check(ensured.problems.size() == 1 && ensured.problems.contains("nowhere"), "only the entry whose Space is not in the Profile has a problem");
  if (ensured.problems.contains("nowhere")) CheckText(ensured.problems.at("nowhere"), "live.nowhere: no Space named Gone in this Profile", "the problem is told as the status line tells it");
  Check(FolderCount(world) == 2, "two folders exist");
  Check(crescent::IsValidSidebarFolders(world.folders, world.registry), "the folders are valid with the Spaces");
  const base::DictValue* review = RecordOf(world, "review");
  Check(review != nullptr, "the review folder exists");
  if (review) {
    CheckText(*review->FindString("name"), "Review", "the folder is named as the entry says");
    CheckText(*review->FindString("space_id"), world.space_ids.at("Work"), "the folder is in the entry's Space");
    CheckText(*review->FindString("parent_id"), "", "the folder is at the top of its Space");
    Check(review->FindBool("collapsed") == false, "the folder is open");
    CheckText(*review->FindString(kLiveScriptKey), "review", "the folder names its entry");
    const base::ListValue* items = review->FindList(kLiveItemsKey);
    Check(items && items->empty(), "the folder has no items yet");
    Check(review->Find(kLiveUpdatedKey) == nullptr, "the folder has never loaded");
  }
  const base::DictValue* reading = RecordOf(world, "reading");
  Check(reading && *reading->FindString("space_id") == world.space_ids.at("Home"), "the reading folder is in Home");

  // Made once for an id: another pass leaves the folders alone, whatever the person called them.
  changed = true;
  const crescent::LiveFoldersEnsured again = crescent::EnsureLiveScriptFolders(file.entries, "Personal", dismissed, world.registry, world.folders, &changed);
  Check(!changed && again.made.empty() && FolderCount(world) == 2, "a folder that exists is not made again");

  // The other Profile's entry is for the other Profile, and the first two are for every Profile that has the Space (review) or named Personal (reading).
  World elsewhere = MakeWorld({"Home", "Work"});
  const crescent::LiveFoldersEnsured theirs = crescent::EnsureLiveScriptFolders(file.entries, "Someone else", dismissed, elsewhere.registry, elsewhere.folders, nullptr);
  CheckText(Joined(theirs.made), "review other", "the Profile that is named makes the entries without a Profile and its own");
  // A Profile's name is matched as a Space's is (case and surrounding space do not matter).
  World shouting = MakeWorld({"Home", "Work"});
  const crescent::LiveFoldersEnsured loud = crescent::EnsureLiveScriptFolders(file.entries, "someone ELSE", dismissed, shouting.registry, shouting.folders, nullptr);
  CheckText(Joined(loud.made), "review other", "the Profile's name is matched without regard to case");
}

void ASpaceIsMatchedByNameAndMustBeReal() {
  const config::LiveFoldersResolved file = Entries("[live.a]\nname = \"A\"\nspace = \"work\"\nrun = [\"scripts/a\"]\n");
  World world = MakeWorld({"Home"});
  AddSpace(world, "Work", /*draft=*/true);
  const base::ListValue dismissed;
  crescent::LiveFoldersEnsured draft = crescent::EnsureLiveScriptFolders(file.entries, "Personal", dismissed, world.registry, world.folders, nullptr);
  Check(draft.made.empty() && draft.problems.contains("a"), "a Space that is still being made is not a Space to make a folder in");
  // The Space is finished: the entry makes its folder (the Space's name is matched without regard to case).
  for (base::Value& value : *world.registry.FindList("spaces")) {
    if (base::DictValue* record = value.GetIfDict(); record && *record->FindString("name") == "Work") record->Remove(crescent::kSpaceDraftKey);
  }
  bool changed = false;
  const crescent::LiveFoldersEnsured made = crescent::EnsureLiveScriptFolders(file.entries, "Personal", dismissed, world.registry, world.folders, &changed);
  Check(changed && Joined(made.made) == "a" && made.problems.empty(), "the folder is made when the Space comes");
  const base::DictValue* record = RecordOf(world, "a");
  Check(record && *record->FindString("space_id") == world.space_ids.at("Work"), "the folder is in the Space whose name matched");
}

void AnEntryThatWaitsMakesNothing() {
  config::LiveFoldersResolved file = Entries(kFile);
  World world = MakeWorld({"Home", "Work"});
  file.entries[0].inert = true;
  file.entries[0].status = "choose a folder for `finance` on this computer";
  const base::ListValue dismissed;
  const crescent::LiveFoldersEnsured ensured = crescent::EnsureLiveScriptFolders(file.entries, "Personal", dismissed, world.registry, world.folders, nullptr);
  Check(!ensured.made.empty() && ensured.made[0] == "reading", "an entry that waits for a place makes no folder (the others do)");
  Check(ensured.problems.contains("review"), "it says why");
  if (ensured.problems.contains("review")) CheckText(ensured.problems.at("review"), "live.review: choose a folder for `finance` on this computer", "the words are the entry's own status");
}

void ADeletedFolderIsNotMadeAgain() {
  const config::LiveFoldersResolved file = Entries(kFile);
  World world = MakeWorld({"Home", "Work"});
  base::ListValue dismissed;
  crescent::EnsureLiveScriptFolders(file.entries, "Personal", dismissed, world.registry, world.folders, nullptr);
  const std::string review_folder = crescent::FolderOfLiveScript(world.folders, "review");
  Check(!review_folder.empty(), "the review folder was made");
  // What Delete Folder does: the ids of the script folders that go are read first, then the folder is deleted, then they are dismissed.
  const std::vector<std::string> going = crescent::LiveScriptIdsOfFolders(world.folders, {review_folder});
  CheckText(Joined(going), "review", "the folder that is deleted names its entry");
  Check(crescent::DeleteSidebarFolder(world.folders, world.registry, review_folder).has_value(), "the folder is deleted");
  Check(crescent::DismissLiveScript(dismissed, "review"), "the entry is dismissed");
  Check(!crescent::DismissLiveScript(dismissed, "review") && dismissed.size() == 1, "it is on the list once");
  Check(crescent::IsLiveScriptDismissed(dismissed, "review") && !crescent::IsLiveScriptDismissed(dismissed, "reading"), "the list says which entries are dismissed");
  bool changed = true;
  const crescent::LiveFoldersEnsured later = crescent::EnsureLiveScriptFolders(file.entries, "Personal", dismissed, world.registry, world.folders, &changed);
  Check(!changed && later.made.empty() && crescent::FolderOfLiveScript(world.folders, "review").empty(), "a deleted folder is not made again");
  Check(!later.problems.contains("review"), "a dismissed entry has no problem to tell");
  // The Space menu's Live Folders asks for it: the entry is taken off the list and the folder is made, a new one.
  Check(crescent::UndismissLiveScript(dismissed, "review") && !crescent::UndismissLiveScript(dismissed, "review"), "the entry is taken off the list once");
  const crescent::LiveFoldersEnsured asked = crescent::EnsureLiveScriptFolders(file.entries, "Personal", dismissed, world.registry, world.folders, &changed);
  Check(changed && Joined(asked.made) == "review", "the folder is made when it is asked for");
  Check(crescent::FolderOfLiveScript(world.folders, "review") != review_folder, "it is a new folder");
}

void TheDismissedListIsShortAndOnlyAScriptFolderNamesAnEntry() {
  base::ListValue dismissed;
  for (size_t i = 0; i < crescent::kMaxDismissedLiveScripts + 50; ++i) crescent::DismissLiveScript(dismissed, "id" + std::to_string(i));
  Check(dismissed.size() == crescent::kMaxDismissedLiveScripts, "the dismissed list keeps at most its limit");
  Check(crescent::IsLiveScriptDismissed(dismissed, "id" + std::to_string(crescent::kMaxDismissedLiveScripts + 49)) && !crescent::IsLiveScriptDismissed(dismissed, "id0"),
        "the newest are kept");
  Check(!crescent::DismissLiveScript(dismissed, ""), "nothing is dismissed without an id");

  World world = MakeWorld({"Work"});
  const std::optional<std::string> plain = crescent::CreateSidebarFolder(world.folders, world.registry, world.space_ids.at("Work"), u"Mine");
  Check(plain.has_value(), "a folder of the person's own is made");
  const base::ListValue none;
  crescent::EnsureLiveScriptFolders(Entries("[live.a]\nname = \"A\"\nspace = \"Work\"\nrun = [\"scripts/a\"]\n").entries, "Personal", none, world.registry, world.folders, nullptr);
  const std::string script_folder = crescent::FolderOfLiveScript(world.folders, "a");
  CheckText(Joined(crescent::LiveScriptIdsOfFolders(world.folders, {*plain, script_folder})), "a", "only a folder with a live_script names an entry");
  Check(crescent::LiveScriptIdsOfFolders(world.folders, {*plain}).empty(), "a folder of the person's own names none");
  const base::DictValue* record = RecordOf(world, "a");
  Check(record && crescent::LiveScriptIdOf(*record) && crescent::FolderOfLiveScript(world.folders, "b").empty(), "a folder is found by its entry, and none for an entry without one");
  base::DictValue feed = base::DictValue().Set(crescent::kLiveFeedKey, "https://example.com/feed.xml");
  Check(!crescent::LiveScriptIdOf(feed), "the folder of a feed is not a folder of a program");
  base::DictValue empty_id = base::DictValue().Set(kLiveScriptKey, "");
  Check(!crescent::LiveScriptIdOf(empty_id), "a live_script with no text is none");
}

// ---- What an answer does ----

std::string IdentityFor(const std::string& url) { return "pin:" + url; }

config::LiveItem Item(const std::string& url, const std::string& title) { return {url, title}; }

std::string StoredIds(const base::DictValue& record) {
  std::string out;
  for (const config::LiveStoredItem& item : crescent::LiveStoredItemsOf(record)) out += (out.empty() ? "" : " ") + item.identity;
  return out;
}

std::string Ids(const std::vector<config::LiveStoredItem>& items) {
  std::string out;
  for (const config::LiveStoredItem& item : items) out += (out.empty() ? "" : " ") + item.identity;
  return out;
}

void ItemsAreShownAsTheBrowserShowsThem() {
  const std::string long_title(400, 'x');
  const std::vector<config::LiveItem> shown = crescent::LiveItemsToShow({
      Item("https://Example.com/One", "One"),
      Item("https://example.org/two", ""),
      Item("ftp://example.com/x", "Not a page"),
      Item("https://user:secret@example.com/c", "Has a password"),
      Item("not an address", "Bad"),
      Item("http://example.com/long", long_title),
  });
  Check(shown.size() == 3, "only the addresses that are pages are shown");
  if (shown.size() == 3) {
    CheckText(shown[0].url, "https://example.com/One", "the address is written as the browser writes it (the host in lower case)");
    CheckText(shown[0].title, "One", "the title the program gave is kept");
    CheckText(shown[1].title, "example.org", "an item with no title is called by its site");
    Check(shown[2].title.size() == config::kMaxLiveItemTitleBytes, "a title is cut at 300 bytes");
  }
}

void AnAnswerAddsAndRemovesItems() {
  const config::LiveFoldersResolved file = Entries(kFile);
  World world = MakeWorld({"Home", "Work"});
  const base::ListValue dismissed;
  crescent::EnsureLiveScriptFolders(file.entries, "Personal", dismissed, world.registry, world.folders, nullptr);
  const std::string folder = crescent::FolderOfLiveScript(world.folders, "review");
  const base::Time t1 = base::Time::FromSecondsSinceUnixEpoch(1'700'000'000);
  const base::Time t2 = t1 + base::Minutes(30);
  const std::string a = "https://example.com/a", b = "https://example.com/b", c = "https://example.com/c", d = "https://example.com/d";

  auto first = crescent::ApplyLiveItems(world.folders, folder, {Item(a, "A"), Item(b, "B"), Item(c, "C")}, {}, t1, &IdentityFor);
  Check(first.has_value(), "the folder takes an answer");
  if (first) {
    CheckText(Ids(first->plan.added), "pin:" + a + " pin:" + b + " pin:" + c, "all three are new, in the program's order");
    Check(first->plan.removed.empty() && first->plan.retitled.empty() && first->plan.own == 0, "nothing else changes");
    CheckText(first->space_id, world.space_ids.at("Work"), "the folder's Space is told");
  }
  const base::DictValue* record = RecordOf(world, "review");
  Check(record != nullptr, "the folder is still there");
  if (!record) return;
  CheckText(StoredIds(*record), "pin:" + a + " pin:" + b + " pin:" + c, "the folder keeps the items");
  Check(base::ValueToTime(*record->Find(kLiveUpdatedKey)) == t1, "the folder says when it was updated");

  // B goes, D comes, A has a new title, C stays.
  auto second = crescent::ApplyLiveItems(world.folders, folder, {Item(a, "A, again"), Item(c, "C"), Item(d, "D")}, {}, t2, &IdentityFor);
  Check(second.has_value(), "the folder takes a second answer");
  if (second) {
    CheckText(Ids(second->plan.added), "pin:" + d, "the new item is added");
    CheckText(Joined(second->plan.removed), "pin:" + b, "the item that went is removed");
    CheckText(Ids(second->plan.retitled), "pin:" + a, "the item that has a new title is told");
    CheckText(Ids(second->plan.items), "pin:" + a + " pin:" + c + " pin:" + d, "the folder holds the answer's items in the program's order");
  }
  record = RecordOf(world, "review");
  CheckText(StoredIds(*record), "pin:" + a + " pin:" + c + " pin:" + d, "the record holds them too");
  Check(base::ValueToTime(*record->Find(kLiveUpdatedKey)) == t2, "and when it was updated");
  CheckText(crescent::LiveStoredItemsOf(*record)[0].title, "A, again", "the stored title is the program's latest");

  // The person closed C's pin: C stays stored, so the program that goes on listing it does not bring it back.
  auto third = crescent::ApplyLiveItems(world.folders, folder, {Item(a, "A, again"), Item(c, "C"), Item(d, "D")}, {}, t2, &IdentityFor);
  Check(third && third->plan.added.empty() && third->plan.removed.empty(), "an item the person closed does not come back while the program lists it");
  // The program stops listing it, and lists it again later: it is a new item then.
  crescent::ApplyLiveItems(world.folders, folder, {Item(a, "A, again"), Item(d, "D")}, {}, t2, &IdentityFor);
  auto fourth = crescent::ApplyLiveItems(world.folders, folder, {Item(a, "A, again"), Item(c, "C"), Item(d, "D")}, {}, t2, &IdentityFor);
  Check(fourth && Ids(fourth->plan.added) == "pin:" + c, "an item that left and came back is added again");

  // An address that one of the person's own pins in the folder holds is not added.
  auto own = crescent::ApplyLiveItems(world.folders, folder, {Item(a, "A, again"), Item(c, "C"), Item(d, "D"), Item("https://example.com/mine", "Mine")}, {"https://example.com/mine"}, t2, &IdentityFor);
  Check(own && own->plan.added.empty() && own->plan.own == 1, "an address the person's own pin holds is not added");
  CheckText(StoredIds(*RecordOf(world, "review")), "pin:" + a + " pin:" + c + " pin:" + d, "and is not stored");

  // The same address twice in an answer is one item.
  auto twice = crescent::ApplyLiveItems(world.folders, folder, {Item(a, "A"), Item(a, "A under another title")}, {}, t2, &IdentityFor);
  Check(twice && twice->plan.items.size() == 1, "an address listed twice is one item");

  // An empty answer is an answer: the folder empties, and it counts as updated.
  auto empty = crescent::ApplyLiveItems(world.folders, folder, {}, {}, t2 + base::Minutes(1), &IdentityFor);
  Check(empty && empty->plan.items.empty() && empty->plan.removed.size() == 1, "an empty answer empties the folder");
  Check(base::ValueToTime(*RecordOf(world, "review")->Find(kLiveUpdatedKey)) == t2 + base::Minutes(1), "and the folder is updated");

  // Another folder is not touched, and a folder that is not there takes nothing.
  Check(RecordOf(world, "reading")->FindList(kLiveItemsKey)->empty() && RecordOf(world, "reading")->Find(kLiveUpdatedKey) == nullptr, "another folder is not touched");
  const base::DictValue before = world.folders.Clone();
  Check(!crescent::ApplyLiveItems(world.folders, "no-such-folder", {Item(a, "A")}, {}, t2, &IdentityFor).has_value() && world.folders == before, "a folder that is not there takes nothing");

  // Early builds stored identities alone: they read as items with no address, and the next answer replaces them.
  base::DictValue old_record = base::DictValue().Set(kLiveItemsKey, base::ListValue().Append("old-pin").Append(base::DictValue().Set("id", "no-url")));
  const std::vector<config::LiveStoredItem> old_items = crescent::LiveStoredItemsOf(old_record);
  Check(old_items.size() == 1 && old_items[0].identity == "old-pin" && old_items[0].url.empty(), "a stored identity with no address is read as an item with none");
}

// ---- Runs ----

crescent::ScriptResult Exited(int code, const std::string& out) {
  crescent::ScriptResult result;
  result.started = true;
  result.run.outcome = config::HookRun::Outcome::kExited;
  result.run.code = code;
  result.out = out;
  return result;
}

const char kAnswer[] = R"([ { "title": "Fix the login page", "url": "https://github.com/acme/app/pull/812" }, { "title": "Update the docs", "url": "https://github.com/acme/app/pull/815" } ])";

// The clock of the tests writes the two times a failure's words carry: when it failed, and when the folder last updated.
struct Clock {
  base::Time at, updated;
  crescent::LiveClock Text() const {
    const base::Time failed = at, loaded = updated;
    return [failed, loaded](base::Time time) -> std::string { return time == failed ? "10:42" : (time == loaded ? "09:10" : "?"); };
  }
};

// What the browser does with a result (live_folders.cc: ScriptRan): the run is taken, and an answer is applied; a failure applies nothing.
struct Taken {
  crescent::LiveTaken taken;
  std::optional<crescent::LiveApplied> applied;
};
Taken Run(World& world, const std::string& entry_id, const crescent::ScriptResult& result, base::TimeTicks ticks, base::Time at, base::TimeDelta every = base::Minutes(30)) {
  Taken out;
  const std::string folder = crescent::FolderOfLiveScript(world.folders, entry_id);
  const base::DictValue* record = crescent::FindSidebarFolder(world.folders, folder);
  base::Time updated;
  if (record && record->Find(kLiveUpdatedKey)) updated = base::ValueToTime(*record->Find(kLiveUpdatedKey)).value_or(base::Time());
  Clock clock{at, updated};
  out.taken = crescent::TakeLiveRun(folder, "Review", updated, "scripts/prs-to-review", 25, every, ticks, at, result, clock.Text());
  if (out.taken.ok) out.applied = crescent::ApplyLiveItems(world.folders, folder, out.taken.shown, {}, at, &IdentityFor);
  return out;
}

void AFailureKeepsTheItemsAndSaysWhy() {
  crescent::ResetLiveRunStatesForTesting();
  const config::LiveFoldersResolved file = Entries(kFile);
  World world = MakeWorld({"Home", "Work"});
  const base::ListValue dismissed;
  crescent::EnsureLiveScriptFolders(file.entries, "Personal", dismissed, world.registry, world.folders, nullptr);
  const std::string folder = crescent::FolderOfLiveScript(world.folders, "review");
  const base::TimeTicks t0 = base::TimeTicks::Now();
  const base::Time at = base::Time::FromSecondsSinceUnixEpoch(1'700'100'000);

  Check(crescent::BeginLiveRun(folder, false, t0, base::Minutes(30)), "a folder that never ran is due");
  const Taken good = Run(world, "review", Exited(0, kAnswer), t0, at);
  Check(good.taken.ok && good.applied && good.applied->plan.added.size() == 2, "an answer is taken and applied");
  const base::DictValue held = world.folders.Clone();
  const crescent::LiveRunState* state = crescent::FindLiveRunState(folder);
  Check(state && !state->running && state->failures == 0 && state->items == 2 && state->skipped == 0 && state->ok == at && state->ran == at, "a run that ended well leaves its counts and times in the state");

  struct Case {
    std::string what;
    crescent::ScriptResult result;
    std::string expected;  // the words as the tooltip has them; "" when the words of the runner's own sentence are not repeated here
  };
  std::vector<Case> cases;
  cases.push_back({"exit 1", Exited(1, ""), "Review: scripts/prs-to-review exited with 1 at 10:42. Last updated 09:10."});
  {
    crescent::ScriptResult timed = Exited(0, "");
    timed.run.outcome = config::HookRun::Outcome::kTimedOut;
    cases.push_back({"a time out", timed, "Review: scripts/prs-to-review timed out at 10:42. Last updated 09:10."});
  }
  {
    crescent::ScriptResult big = Exited(0, kAnswer);
    big.over_limit = true;
    cases.push_back({"too much output", big, ""});
  }
  cases.push_back({"text that is not JSON", Exited(0, "Loading..."), ""});
  cases.push_back({"JSON that is not a list of items", Exited(0, "{\"count\": 3}"), ""});
  {
    crescent::ScriptResult never;
    never.started = false;
    never.skipped = "Turn on Run my programs in Settings > Advanced";
    cases.push_back({"a program that never started", never, "Review: Turn on Run my programs in Settings > Advanced. Last updated 09:10."});
  }
  base::TimeTicks ticks = t0;
  for (const Case& one : cases) {
    // The next run, after the retry time of the failures so far (the folder is due when the state says so).
    ticks += base::Hours(2);
    Check(crescent::BeginLiveRun(folder, true, ticks, base::Minutes(30)), one.what + ": the folder is run");
    const base::Time failed_at = at + base::Hours(1);
    const Taken failed = Run(world, "review", one.result, ticks, failed_at);
    Check(!failed.taken.ok && !failed.applied.has_value(), one.what + ": the run is a failure and applies nothing");
    Check(world.folders == held, one.what + ": the folder keeps its items");
    if (!one.expected.empty()) CheckText(failed.taken.words, one.expected, one.what + ": the words");
    Check(!failed.taken.words.empty() && failed.taken.words.find("Last updated") != std::string::npos, one.what + ": the words say when the folder last updated: " + failed.taken.words);
    state = crescent::FindLiveRunState(folder);
    Check(state && !state->running && state->failure == failed.taken.words && state->failures >= 1, one.what + ": the state keeps the words");
    crescent::AbandonLiveRun(folder);  // so that the next case starts from a folder that is not running
  }
  // A folder that never loaded says only when its program failed.
  crescent::ResetLiveRunStatesForTesting();
  const Clock clock{at + base::Hours(2), base::Time()};
  const crescent::LiveTaken fresh = crescent::TakeLiveRun("another", "Review", base::Time(), "scripts/prs-to-review", 25, base::Minutes(30), t0, clock.at, Exited(1, ""), clock.Text());
  CheckText(fresh.words, "Review: scripts/prs-to-review exited with 1 at 10:42.", "a folder that never loaded says only when it failed");
}

void TheRetryTimesAndOneRunAtATime() {
  crescent::ResetLiveRunStatesForTesting();
  const std::string folder = "folder-retry";
  const base::TimeDelta every = base::Minutes(30);
  base::TimeTicks t = base::TimeTicks::Now();
  const base::Time at = base::Time::FromSecondsSinceUnixEpoch(1'700'200'000);
  Check(crescent::BeginLiveRun(folder, false, t, every), "a folder that never ran is due");
  Check(!crescent::BeginLiveRun(folder, false, t, every) && !crescent::BeginLiveRun(folder, true, t, every), "one run at a time, even for Refresh Now");
  crescent::EndLiveRun(folder, false, t, every, at, "words one");
  // 5, 10 and 20 minutes after the first three failures, then the folder's own interval.
  int failure = 0;
  for (const int seconds : {300, 600, 1200, 1800}) {
    ++failure;
    const base::TimeDelta wait = base::Seconds(seconds);
    Check(!crescent::BeginLiveRun(folder, false, t + wait - base::Seconds(1), every), "failure " + std::to_string(failure) + ": not due a second before the retry time");
    Check(crescent::BeginLiveRun(folder, false, t + wait, every), "failure " + std::to_string(failure) + ": due at the retry time");
    t += wait;
    crescent::EndLiveRun(folder, false, t, every, at, "words " + std::to_string(failure + 1));
  }
  const crescent::LiveRunState* state = crescent::FindLiveRunState(folder);
  Check(state && state->failures == 5 && state->failure == "words 5", "the failures in a row are counted, and the last words kept");
  // A folder whose own interval is shorter than the retry time is not made to wait longer than that interval.
  crescent::ResetLiveRunStatesForTesting();
  const base::TimeDelta short_every = base::Minutes(5);
  crescent::BeginLiveRun(folder, false, t, short_every);
  crescent::EndLiveRun(folder, false, t, short_every, at, "x");
  crescent::EndLiveRun(folder, false, t, short_every, at, "x");
  Check(crescent::BeginLiveRun(folder, false, t + short_every, short_every), "no retry waits longer than the folder's interval");
  crescent::EndLiveRun(folder, true, t, short_every, at, "");
  state = crescent::FindLiveRunState(folder);
  Check(state && state->failures == 0 && state->failure.empty(), "a success forgets the failures");
  Check(!crescent::BeginLiveRun(folder, false, t + short_every - base::Seconds(1), short_every) && crescent::BeginLiveRun(folder, false, t + short_every * 2, short_every),
        "after a success the folder is due again after its interval");
  // A window that went away takes the run with it: the next window asks at once.
  crescent::AbandonLiveRun(folder);
  Check(crescent::BeginLiveRun(folder, false, t, short_every), "a run nobody answered is made again at once");
  // Refresh Now runs a folder that is not due.
  crescent::EndLiveRun(folder, true, t, short_every, at, "");
  Check(!crescent::BeginLiveRun(folder, false, t + base::Seconds(1), short_every) && crescent::BeginLiveRun(folder, true, t + base::Seconds(1), short_every), "Refresh Now runs a folder that is not due");
  crescent::ResetLiveRunStatesForTesting();
}

// ---- The mark and the tooltip ----

base::DictValue ScriptRecord(bool loaded) {
  base::DictValue record = base::DictValue().Set("id", "f").Set("name", "Review").Set(kLiveScriptKey, "review").Set(kLiveItemsKey, base::ListValue());
  if (loaded) record.Set(kLiveUpdatedKey, base::TimeToValue(base::Time::FromSecondsSinceUnixEpoch(1'700'000'000)));
  return record;
}

crescent::LiveRunState Failed(int times) {
  crescent::LiveRunState state;
  state.failures = times;
  if (times) state.failure = "Review: scripts/prs-to-review exited with 1 at 10:42. Last updated 09:10.";
  return state;
}

void TheMarkRule() {
  const config::LiveFoldersResolved file = Entries(kFile);
  const config::LiveFolderEntry* entry = file.Find("review");
  Check(entry != nullptr, "the entry is there");
  if (!entry) return;
  const base::DictValue loaded = ScriptRecord(true);
  const base::DictValue fresh = ScriptRecord(false);
  const crescent::LiveRunState first = Failed(1), second = Failed(2), third = Failed(3), none = Failed(0);
  Check(!crescent::NoticeOfLiveFolder(loaded, entry, "Personal", &first).mark, "the first failure of a folder that loaded shows no mark");
  Check(!crescent::NoticeOfLiveFolder(loaded, entry, "Personal", &second).mark, "nor the second");
  const crescent::LiveNotice third_loaded = crescent::NoticeOfLiveFolder(loaded, entry, "Personal", &third);
  Check(third_loaded.mark, "the third in a row does");
  CheckText(third_loaded.tooltip, third.failure, "the tooltip is the words of the failure");
  const crescent::LiveNotice first_fresh = crescent::NoticeOfLiveFolder(fresh, entry, "Personal", &first);
  Check(first_fresh.mark, "the first failure of a folder that never loaded shows the mark");
  CheckText(first_fresh.tooltip, first.failure, "with the failure's words");
  const crescent::LiveNotice good = crescent::NoticeOfLiveFolder(loaded, entry, "Personal", &none);
  Check(!good.mark && good.tooltip.empty(), "the next success takes the mark away");
  const crescent::LiveNotice unknown = crescent::NoticeOfLiveFolder(loaded, entry, "Personal", nullptr);
  Check(!unknown.mark && unknown.tooltip.empty(), "a folder that has not run has no mark");

  // A folder that is not run says why, and never the failure of an earlier run.
  const crescent::LiveNotice gone = crescent::NoticeOfLiveFolder(loaded, nullptr, "Personal", &third);
  Check(!gone.mark, "a folder whose entry left the file has no mark");
  CheckText(gone.tooltip, "Not updating: live-folders.toml has no [live.review]", "it says that the file has no such entry");
  CheckText(crescent::LiveNotUpdatingText(loaded, nullptr, "Personal"), gone.tooltip, "the same words are told for config-status.json");
  config::LiveFolderEntry elsewhere = *entry;
  elsewhere.profile = "Someone else";
  CheckText(crescent::NoticeOfLiveFolder(loaded, &elsewhere, "Personal", &third).tooltip, "Not updating: [live.review] is for the Profile Someone else", "an entry for another Profile says so");
  config::LiveFolderEntry waiting = *entry;
  waiting.inert = true;
  waiting.status = "choose a folder for `finance` on this computer";
  CheckText(crescent::NoticeOfLiveFolder(loaded, &waiting, "Personal", &third).tooltip, "Not updating: choose a folder for `finance` on this computer", "an entry that waits for a place says so");

  // The folder of a feed has no mark and no tooltip here.
  base::DictValue feed = base::DictValue().Set("id", "g").Set("name", "News").Set(crescent::kLiveFeedKey, "https://example.com/feed.xml");
  const crescent::LiveNotice feed_notice = crescent::NoticeOfLiveFolder(feed, entry, "Personal", &third);
  Check(!feed_notice.mark && feed_notice.tooltip.empty(), "the folder of a feed has neither");
  Check(crescent::LiveEntryIsForProfile(*entry, "Anyone") && !crescent::LiveEntryIsForProfile(elsewhere, "Personal") && crescent::LiveEntryIsForProfile(elsewhere, "someone else"),
        "an entry is for the Profile it names, or for every Profile");
}

void ATimeIsWrittenForAPerson() {
  const base::Time now = base::Time::Now();
  const std::string today = crescent::LiveClockText(now);
  Check(!today.empty() && today.find(':') != std::string::npos && today.find("AM") == std::string::npos && today.find("PM") == std::string::npos, "a time today is a time of day on a 24-hour clock: " + today);
  const std::string earlier = crescent::LiveClockText(now - base::Days(3));
  Check(earlier.size() > today.size(), "a time on another day has its date too: " + earlier);
}

}  // namespace

int main() {
  base::AtExitManager exit_manager;
  CHECK(base::i18n::InitializeICU());  // GURL's host tables, and the time formats
  EntriesMakeTheirFolders();
  ASpaceIsMatchedByNameAndMustBeReal();
  AnEntryThatWaitsMakesNothing();
  ADeletedFolderIsNotMadeAgain();
  TheDismissedListIsShortAndOnlyAScriptFolderNamesAnEntry();
  ItemsAreShownAsTheBrowserShowsThem();
  AnAnswerAddsAndRemovesItems();
  AFailureKeepsTheItemsAndSaysWhy();
  TheRetryTimesAndOneRunAtATime();
  TheMarkRule();
  ATimeIsWrittenForAPerson();
  printf("live script: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
