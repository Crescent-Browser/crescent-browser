// Copyright 2026 Crescent Authors. MIT License.
// Live Folders that a person's program fills (live-folders.toml, v0.2 step 3, PR 3.8), with no window and no program: the plain functions that decide what a folder holds and
// says (live_script_state.h), and the engine the browser runs (live_folder_engine.h) over stand-ins for its windows, its Profiles, the feed reader and the program runner. The
// runner's results are canned (a ScriptResult is what the runner gives back). The last part runs on the real config service and a temporary folder.
//
//   * an entry makes its folder once per id, at the top of its Space (named as the entry says, open, with `live_script` and no items): for the Profile it names (or every Profile),
//     with the Space's name matched as links.toml's are; a Space that is not there (or is still a draft) says so and makes nothing, and the folder is made when the Space comes;
//     an entry that waits for a place of this computer makes nothing; a folder the person deleted (or whose Space they deleted) is not made again until the Space menu's Live
//     Folders asks (the dismissed list);
//   * an answer adds the new items and drops the ones that went in every window of the Profile, keeps the identity of the ones that stay (with the program's latest title),
//     leaves out an address that the person's own pins hold already, and an empty answer empties the folder; an item the person closed stays closed, in later windows and after
//     a restart, until it leaves the list; a tab or pin that the person has unpinned or moved out of the folder is theirs, whatever the list does: it is never closed,
//     forgotten or retitled, and a stored item they took stays stored and closed, so that it is not added again after they remove their copy, also in a folder that was
//     moved to another Space and has a new id;
//   * a run that fails (exit code, time, too much output, text that is not an answer, a program that never started) changes nothing in the folder, tells why in the words the
//     tooltip has, and moves the next try to 5, 10 and 20 minutes after the run started, then to the folder's own interval; one at a time; Refresh Now forces a try;
//   * one run serves every window; a window that closes while another stays changes nothing; the last one cancels the Profile's runs; a private window runs nothing; the
//     switch turning on, a change of what an entry runs and a place chosen again make folders due at once; a run the runner's full queue refuses is no failure and is asked
//     for again at the next tick;
//   * the mark shows after the first failure of a folder that never loaded and after the third in a row of one that did, goes with the next success, and a folder whose entry
//     is gone (or is for another Profile, or waits for a place, or programs cannot run) says why it is not updating instead;
//   * the Space menu offers an entry in the Space its folder would be made in, and a Live Folder that Delete Space with Move takes to another Space arrives as a plain folder;
//   * config-status.json lists the programs and the folders.
#include <stdint.h>
#include <stdio.h>

#include <algorithm>
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/at_exit.h"
#include "base/check_op.h"
#include "base/command_line.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "base/functional/function_ref.h"
#include "base/i18n/icu_util.h"
#include "base/json/json_reader.h"
#include "base/json/values_util.h"
#include "base/memory/raw_ptr.h"
#include "base/run_loop.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "base/test/task_environment.h"
#include "base/test/test_timeouts.h"
#include "base/time/time.h"
#include "base/uuid.h"
#include "base/values.h"
#include "components/prefs/pref_registry_simple.h"
#include "components/prefs/testing_pref_service.h"
#include "crescent/config_service.h"
#include "crescent/folder_registry.h"
#include "crescent/live_folder_engine.h"
#include "crescent/live_folder_file_entries.h"
#include "crescent/live_folders.h"
#include "crescent/live_script_state.h"
#include "crescent/script_runner.h"
#include "crescent/space_operations.h"
#include "crescent/spaces_board_policy.h"
#include "crescent/window_pins_policy.h"
#include "crescent/workspace_registry.h"
#include "url/gurl.h"
#include <native/core/config/live_folders_map.h>
#include <native/core/config/program_queue.h>
#include <native/core/config/program_rules.h>
#include <native/core/config/program_status.h>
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

void TheWordsOfAFailure() {
  crescent::ResetLiveRunStatesForTesting();
  const std::string folder = "folder-words";
  const base::TimeTicks t0 = base::TimeTicks::Now();
  const base::Time at = base::Time::FromSecondsSinceUnixEpoch(1'700'100'000);
  const base::Time loaded = at - base::Hours(1);
  const auto run = [&folder](const crescent::ScriptResult& result, base::TimeTicks ticks, base::Time when, base::Time updated) {
    const Clock clock{when, updated};
    return crescent::TakeLiveRun(folder, "Review", updated, "scripts/prs-to-review", 25, base::Minutes(30), ticks, when, result, clock.Text());
  };
  Check(crescent::BeginLiveRun(folder, false, t0, base::Minutes(30)), "a folder that never ran is due");
  const crescent::LiveTaken good = run(Exited(0, kAnswer), t0, loaded, base::Time());
  Check(good.ok && good.shown.size() == 2, "an answer is taken");
  const crescent::LiveRunState* state = crescent::FindLiveRunState(folder);
  Check(state && !state->schedule.running && state->schedule.failures == 0 && state->items == 2 && state->skipped == 0 && state->ok == loaded && state->ran == loaded,
        "a run that ended well leaves its counts and times in the state");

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
    const crescent::LiveTaken failed = run(one.result, ticks, failed_at, loaded);
    Check(!failed.ok && failed.shown.empty(), one.what + ": the run is a failure and gives no items");
    if (!one.expected.empty()) CheckText(failed.words, one.expected, one.what + ": the words");
    Check(!failed.words.empty() && failed.words.find("Last updated") != std::string::npos, one.what + ": the words say when the folder last updated: " + failed.words);
    state = crescent::FindLiveRunState(folder);
    Check(state && !state->schedule.running && state->failure == failed.words && state->schedule.failures >= 1, one.what + ": the state keeps the words");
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
  // Each run takes two minutes to end: the waits are counted from its start.
  crescent::EndLiveRun(folder, false, t + base::Minutes(2), every, at, "words one");
  // 5, 10 and 20 minutes after the first three failures, then the folder's own interval.
  int failure = 0;
  for (const int seconds : {300, 600, 1200, 1800}) {
    ++failure;
    const base::TimeDelta wait = base::Seconds(seconds);
    Check(!crescent::BeginLiveRun(folder, false, t + wait - base::Seconds(1), every), "failure " + std::to_string(failure) + ": not due a second before the retry time");
    Check(crescent::BeginLiveRun(folder, false, t + wait, every), "failure " + std::to_string(failure) + ": due at the retry time");
    t += wait;
    crescent::EndLiveRun(folder, false, t + base::Minutes(2), every, at, "words " + std::to_string(failure + 1));
  }
  const crescent::LiveRunState* state = crescent::FindLiveRunState(folder);
  Check(state && state->schedule.failures == 5 && state->failure == "words 5", "the failures in a row are counted, and the last words kept");
  // A folder whose own interval is shorter than the retry time is not made to wait longer than that interval.
  crescent::ResetLiveRunStatesForTesting();
  const base::TimeDelta short_every = base::Minutes(5);
  crescent::BeginLiveRun(folder, false, t, short_every);
  crescent::EndLiveRun(folder, false, t, short_every, at, "x");
  crescent::EndLiveRun(folder, false, t, short_every, at, "x");
  Check(crescent::BeginLiveRun(folder, false, t + short_every, short_every), "no retry waits longer than the folder's interval");
  crescent::EndLiveRun(folder, true, t, short_every, at, "");
  state = crescent::FindLiveRunState(folder);
  Check(state && state->schedule.failures == 0 && state->failure.empty(), "a success forgets the failures");
  Check(!crescent::BeginLiveRun(folder, false, t + short_every * 2 - base::Seconds(1), short_every) && crescent::BeginLiveRun(folder, false, t + short_every * 2, short_every),
        "after a success the folder is due again after its interval");
  // A run that nothing is recorded for leaves the folder due as it was before.
  crescent::AbandonLiveRun(folder);
  Check(crescent::BeginLiveRun(folder, false, t + short_every * 2, short_every), "a run nobody answered is made again");
  // Refresh Now runs a folder that is not due.
  t += short_every * 2;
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
  state.schedule.failures = times;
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

  // While no program can start, the folder says that, and shows no mark of an earlier failure.
  const crescent::LiveNotice off = crescent::NoticeOfLiveFolder(loaded, entry, "Personal", &third, config::kProgramsSwitchMessage);
  Check(!off.mark, "no mark while the switch is off");
  CheckText(off.tooltip, std::string("Not updating: ") + config::kProgramsSwitchMessage, "it says why");
  CheckText(crescent::LiveNotUpdatingText(loaded, nullptr, "Personal", config::kProgramsSwitchMessage), "Not updating: live-folders.toml has no [live.review]", "a missing entry comes first");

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

// ---- The engine the browser runs (live_folder_engine.h), with stand-ins for its windows, its Profiles, the feed reader and the program runner ----

struct FakeTab {
  std::string identity, url, title, folder, space;
  bool open = false;  // the person has opened it
  bool pinned = true;
  std::string name = {};  // what the person named the pin
};
struct FakeWindowState {
  std::vector<FakeTab> tabs;
  int redraws = 0;
  std::vector<size_t> made_room;  // for each MakeRoomFor, how many tabs were about to close
};
// A report of a pin waiting for the pin-sync pass, as window_pins.cc's PinNote.
struct FakeReport {
  crescent::PinChangeKind kind = crescent::PinChangeKind::kEdit;
  crescent::PinFacts facts;
  raw_ptr<FakeWindowState> source = nullptr;  // the window of the tab that changed; none when no page is left to report it by
};
struct FakeFetch {
  std::string address;
  base::OnceCallback<void(std::optional<crescent::LiveFeedAnswer>)> done;
};
struct FakeProfileState {
  std::string key, name;
  bool is_private = false;
  TestingPrefServiceSimple prefs;
  std::vector<std::unique_ptr<FakeWindowState>> windows;
  std::map<std::string, std::string> space_ids;          // a Space's name -> its id
  std::map<std::string, crescent::LiveKeptPin> kept;     // the pins the Profile keeps, by identity
  std::vector<std::string> forgotten;                    // the pins the Profile was told to stop keeping
  std::vector<std::string> dropped;                      // the identities that are no pin any more (Keep as Pin)
  int own_pins = 0;                                      // identities given to pins made the person's
  std::map<std::string, std::string> retitled_pins;      // identity -> the title the Profile was told
  std::vector<FakeFetch> fetches;
  std::vector<FakeReport> waiting;                       // for the pin-sync pass
  int renewed = 0;                                       // identities given to copies that stayed as ordinary tabs
};

// ---- The pin sync ----
// window_pins.cc needs a browser, so these put its steps over the fake windows. What is decided is decided by the browser's own rules (window_pins_policy.h): which of
// two reports of a pin waits for the pass (QueuePinReport), and what the pass does in each window (PlanPinSync).

crescent::PinFacts FactsOfTab(const FakeTab& tab) {
  crescent::PinFacts facts;
  facts.identity = tab.identity;
  facts.space = tab.space;
  facts.folder = tab.folder;
  facts.name = tab.name;
  facts.saved_url = tab.url;
  facts.pinned = tab.pinned;
  return facts;
}

void QueueFakeReport(FakeProfileState& profile, FakeReport report) {
  const std::string identity = report.facts.identity;
  crescent::QueuePinReport(profile.waiting, std::move(report), [&identity](const FakeReport& other) { return other.facts.identity == identity; });
}

// The tab `identity` of `window` reports a change (NotifyPinChanged).
void Report(FakeProfileState& profile, FakeWindowState* window, const std::string& identity, crescent::PinChangeKind kind) {
  const auto tab = std::ranges::find(window->tabs, identity, &FakeTab::identity);
  CHECK(tab != window->tabs.end());
  QueueFakeReport(profile, {kind, FactsOfTab(*tab), window});
}

// NotifyPinGone.
void ReportGone(FakeProfileState& profile, const std::string& identity) {
  crescent::PinFacts facts;
  facts.identity = identity;
  std::erase_if(profile.waiting, [&identity](const FakeReport& report) { return report.facts.identity == identity; });
  profile.waiting.push_back({crescent::PinChangeKind::kGone, std::move(facts), nullptr});
}

// One copy leaves a window, as window_pins.cc's LetCopyGo: closed, or left as an ordinary tab under an identity of its own.
void LetFakeCopyGo(FakeProfileState& profile, FakeWindowState& window, size_t index, bool keep_page) {
  if (!keep_page) {
    window.tabs.erase(window.tabs.begin() + static_cast<std::ptrdiff_t>(index));
    return;
  }
  FakeTab& tab = window.tabs[index];
  tab.identity = "tab:" + base::NumberToString(++profile.renewed);
  tab.pinned = false;
  tab.folder.clear();
}

// The pass (FlushNotes).
void Pass(FakeProfileState& profile) {
  std::vector<FakeReport> reports = std::move(profile.waiting);
  profile.waiting.clear();
  for (const FakeReport& report : reports) {
    const std::string identity = report.facts.identity;
    FakeWindowState* source = report.source;
    const FakeTab* changed = nullptr;
    if (source) {
      const auto tab = std::ranges::find(source->tabs, identity, &FakeTab::identity);
      if (tab != source->tabs.end()) changed = &*tab;
    }
    const crescent::PinFacts facts = changed ? FactsOfTab(*changed) : report.facts;
    const bool made_pin = report.kind == crescent::PinChangeKind::kPin || report.kind == crescent::PinChangeKind::kPinnedHere;
    if (made_pin && facts.pinned && !changed) continue;  // gone before it was seen
    std::vector<crescent::WindowHolds> holds;
    std::vector<std::vector<size_t>> at;  // where each window's copies are
    for (const auto& window : profile.windows) {
      crescent::WindowHolds hold;
      hold.holds_source = changed && window.get() == source;
      size_t others = 0;
      at.emplace_back();
      for (size_t i = 0; i < window->tabs.size(); ++i) {
        const FakeTab& tab = window->tabs[i];
        if (&tab == changed) continue;
        if (!tab.pinned || tab.identity != identity) {
          ++others;
          continue;
        }
        hold.held.push_back({FactsOfTab(tab), !tab.open});
        at.back().push_back(i);
      }
      hold.has_other_tabs = others > 0 || hold.holds_source;
      holds.push_back(std::move(hold));
    }
    if (facts.pinned) {
      profile.kept[identity] = {identity, facts.saved_url, facts.folder};
    } else {
      profile.kept.erase(identity);
    }
    const std::vector<crescent::PinSyncStep> steps = crescent::PlanPinSync(facts, holds);
    // Last copy first, so that an earlier one keeps its place.
    for (auto step = steps.rbegin(); step != steps.rend(); ++step) {
      FakeWindowState& window = *profile.windows[step->window];
      switch (step->action) {
        case crescent::PinSyncAction::kAdd:
          window.tabs.push_back({identity, facts.saved_url, facts.name, facts.folder, facts.space, false, true, facts.name});
          break;
        case crescent::PinSyncAction::kUpdate: {
          FakeTab& tab = window.tabs[at[step->window][step->held]];
          tab.folder = facts.folder;
          tab.space = facts.space;
          tab.name = facts.name;
          break;
        }
        case crescent::PinSyncAction::kClose:
          LetFakeCopyGo(profile, window, at[step->window][step->held], /*keep_page=*/false);
          break;
        case crescent::PinSyncAction::kUnpin:
          LetFakeCopyGo(profile, window, at[step->window][step->held], /*keep_page=*/true);
          break;
      }
    }
  }
}

class FakeWindow : public crescent::LiveFolderWindow {
 public:
  FakeWindow(FakeProfileState* profile, FakeWindowState* state) : profile_(profile), state_(state) {}
  std::vector<crescent::LiveTab> Tabs() override {
    std::vector<crescent::LiveTab> tabs;
    listed_.clear();
    for (const FakeTab& tab : state_->tabs) tabs.push_back({tab.identity, tab.folder, tab.pinned, !tab.open});
    listed_ = tabs;
    return tabs;
  }
  void AddPins(const std::vector<crescent::LivePin>& pins, const std::string& space_id) override {
    for (const crescent::LivePin& pin : pins) {
      state_->tabs.push_back({pin.identity, pin.url, pin.title, pin.folder, space_id});
      profile_->kept.emplace(pin.identity, crescent::LiveKeptPin{pin.identity, pin.url, pin.folder});
    }
  }
  // As the browser's close goes: the Profile stops keeping the pin, the page goes, and the Live Folders are told of it as they are of a pin the person removes. The browser's
  // own pass leaves such a close out; a close that was told all the same must record nothing, as the fill closes only what its folder no longer holds.
  void ClosePin(size_t index) override {
    const std::string identity = listed_.at(index).identity;
    const auto at = Listed(index);
    if (at != state_->tabs.end()) state_->tabs.erase(at);
    profile_->kept.erase(identity);
    crescent::NoteLiveItemRemoved(&profile_->prefs, identity);
  }
  bool RetitleUnopened(size_t index, const std::string& title) override {
    const auto tab = Listed(index);
    if (tab == state_->tabs.end() || tab->open) return false;
    tab->title = title;
    return true;
  }
  // As the browser's: the pin takes a new identity, goes to the end of its folder, and reports itself made a pin. The other windows are given it by the pass.
  std::string MakeOwnPin(size_t index) override {
    const auto at = Listed(index);
    if (at == state_->tabs.end() || !at->pinned) return std::string();
    FakeTab tab = *at;
    tab.identity = "own:" + base::NumberToString(++profile_->own_pins);
    state_->tabs.erase(at);
    state_->tabs.push_back(tab);
    Report(*profile_, state_, tab.identity, crescent::PinChangeKind::kPinnedHere);
    return tab.identity;
  }
  void LetGoOfCopy(size_t index, bool keep_page) override {
    const auto at = Listed(index);
    if (at != state_->tabs.end()) LetFakeCopyGo(*profile_, *state_, static_cast<size_t>(at - state_->tabs.begin()), keep_page);
  }
  // As the browser's: a window whose tabs are all about to close is given a blank one.
  void MakeRoomFor(const std::vector<size_t>& closing) override {
    state_->made_room.push_back(closing.size());
    if (closing.size() >= state_->tabs.size()) state_->tabs.push_back({"blank", "about:blank", "", "", "", true, false});
  }
  void Redraw() override { ++state_->redraws; }

 private:
  const raw_ptr<FakeProfileState> profile_;
  const raw_ptr<FakeWindowState> state_;
  std::vector<crescent::LiveTab> listed_;  // what Tabs() last gave

  // The tab that was at `index` of it, wherever it is now.
  std::vector<FakeTab>::iterator Listed(size_t index) {
    const crescent::LiveTab& listed = listed_.at(index);
    return std::ranges::find_if(state_->tabs, [&listed](const FakeTab& tab) { return tab.identity == listed.identity && tab.pinned == listed.pinned && tab.folder == listed.folder; });
  }
};

class FakeProfile : public crescent::LiveFolderProfile {
 public:
  explicit FakeProfile(FakeProfileState* state) : state_(state) {}
  std::string Key() override { return state_->key; }
  std::string Name() override { return state_->name; }
  bool IsPrivate() override { return state_->is_private; }
  PrefService* Prefs() override { return &state_->prefs; }
  std::vector<std::unique_ptr<crescent::LiveFolderWindow>> Windows() override {
    std::vector<std::unique_ptr<crescent::LiveFolderWindow>> windows;
    for (const auto& window : state_->windows) windows.push_back(std::make_unique<FakeWindow>(state_, window.get()));
    return windows;
  }
  std::vector<crescent::LiveKeptPin> KeptPins() override {
    Pass(*state_);  // as the browser's (FlushPinSync)
    std::vector<crescent::LiveKeptPin> pins;
    for (const auto& [identity, pin] : state_->kept) pins.push_back(pin);
    return pins;
  }
  void ForgetPin(const std::string& identity) override {
    state_->forgotten.push_back(identity);
    state_->kept.erase(identity);
  }
  // As the browser's: it stops keeping the pin and reports it gone. No window is touched until the pass.
  void DropPin(const std::string& identity) override {
    state_->dropped.push_back(identity);
    state_->kept.erase(identity);
    ReportGone(*state_, identity);
  }
  void UpdatePinTitle(const std::string& identity, const std::string& title) override { state_->retitled_pins[identity] = title; }
  std::string IdentityFor(const std::string& text) override { return "pin:" + text; }
  void FetchFeed(const GURL& address, base::OnceCallback<void(std::optional<crescent::LiveFeedAnswer>)> done) override {
    state_->fetches.push_back({address.spec(), std::move(done)});
  }

 private:
  const raw_ptr<FakeProfileState> state_;
};

struct FakeRun {
  uint64_t number = 0;
  std::string id;
  std::vector<std::string> argv;
  std::vector<std::string> secrets;
  base::FilePath declared_in;
  base::OnceCallback<void(crescent::ScriptResult)> done;
};

class FakeBrowser : public crescent::LiveFolderHost {
 public:
  // LiveFolderHost
  std::vector<std::string> ProfileKeys() override {
    std::vector<std::string> keys;
    for (const auto& profile : profiles) {
      if (!profile->is_private && !profile->windows.empty()) keys.push_back(profile->key);
    }
    return keys;
  }
  std::unique_ptr<crescent::LiveFolderProfile> FindProfile(const std::string& key) override {
    for (const auto& profile : profiles) {
      if (!profile->is_private && profile->key == key && !profile->windows.empty()) return std::make_unique<FakeProfile>(profile.get());
    }
    return nullptr;
  }
  uint64_t RunProgram(crescent::ScriptRequest request, base::OnceCallback<void(crescent::ScriptResult)> done) override {
    // The runner's own queue (program_queue.h): one Live Folder program runs, so many wait, and the rest are refused, later, as the runner refuses them.
    const config::ProgramAdmitted admitted = queue.Add(++last_run, config::ScriptKind::kLiveFolder, "");
    std::vector<FakeRun>& list = admitted.admission == config::ProgramAdmission::kRefused ? refused : runs;
    list.push_back({last_run, request.id, request.argv, request.secrets, request.declared_in, std::move(done)});
    ++started;
    return last_run;
  }
  // The runner answers a cancelled run later, as a test does with Cancelled().
  void CancelProgram(uint64_t run) override { cancelled.push_back(run); }
  void CancelProgramUnlessStarted(uint64_t run) override { unless_started.push_back(run); }
  // Tells every refused run that it was refused.
  void AnswerRefused() {
    std::vector<FakeRun> told = std::move(refused);
    refused.clear();
    for (FakeRun& run : told) {
      crescent::ScriptResult result;
      result.skipped = config::kTooManyRefreshesMessage;
      std::move(run.done).Run(std::move(result));
    }
  }
  std::string ProgramsRefusal() override { return refusal; }
  base::FilePath DeclaringFile(const std::string& file) override { return config_folder.AppendASCII(file); }
  base::TimeTicks Ticks() override { return ticks; }
  base::Time Now() override { return now; }
  std::string ClockText(base::Time) override { return "10:42"; }

  // ---- What the tests do ----
  FakeProfileState& AddProfile(const std::string& name, std::initializer_list<const char*> spaces) {
    auto profile = std::make_unique<FakeProfileState>();
    profile->name = name;
    profile->key = "/profiles/" + name;
    profile->prefs.registry()->RegisterDictionaryPref(crescent::kWorkspaceRegistryPref);
    profile->prefs.registry()->RegisterDictionaryPref(crescent::kSidebarFoldersPref);
    profile->prefs.registry()->RegisterListPref(crescent::kLiveScriptDismissedPref);
    World world = MakeWorld(spaces);
    profile->space_ids = world.space_ids;
    profile->prefs.SetDict(crescent::kWorkspaceRegistryPref, std::move(world.registry));
    profiles.push_back(std::move(profile));
    return *profiles.back();
  }
  FakeWindowState* AddWindow(FakeProfileState& profile) {
    profile.windows.push_back(std::make_unique<FakeWindowState>());
    return profile.windows.back().get();
  }
  // As the browser does: the engine hears of the Profile's last window only (ChromeLiveFolders::OnBrowserClosed in live_folders.cc).
  void CloseWindow(FakeProfileState& profile, FakeWindowState* window) {
    std::erase_if(profile.windows, [window](const auto& held) { return held.get() == window; });
    if (profile.windows.empty() && !profile.is_private) engine.LastWindowClosed(profile.key);
  }
  void Refresh(FakeProfileState& profile) {
    FakeProfile wrapped(&profile);
    engine.Refresh(wrapped);
  }
  void RefreshNow(FakeProfileState& profile, const std::string& folder) {
    FakeProfile wrapped(&profile);
    engine.RefreshNow(wrapped, folder);
  }
  void Fill(FakeProfileState& profile, FakeWindowState* window) {
    FakeProfile wrapped(&profile);
    FakeWindow filled(&profile, window);
    engine.Fill(wrapped, filled);
  }
  // Keep as Pin on the row of the item `name` in this window, as the row's menu asks for it.
  bool KeepAsPin(FakeProfileState& profile, FakeWindowState* window, const std::string& name) {
    FakeProfile wrapped(&profile);
    FakeWindow asked(&profile, window);
    const std::vector<crescent::LiveTab> tabs = asked.Tabs();
    for (size_t i = 0; i < tabs.size(); ++i) {
      if (window->tabs[i].url == "https://example.com/" + name) return engine.KeepAsPin(wrapped, asked, i);
    }
    return false;
  }
  bool Remove(FakeProfileState& profile, const std::string& folder, const std::string& identity) {
    FakeProfile wrapped(&profile);
    return engine.RemoveRow(wrapped, folder, identity);
  }
  crescent::LiveFolderNotice Notice(FakeProfileState& profile, const std::string& folder) {
    FakeProfile wrapped(&profile);
    return engine.Notice(wrapped, folder);
  }
  // One minute passes: every window has its own timer, as in the browser.
  void Minute() {
    ticks += base::Minutes(1);
    now += base::Minutes(1);
    for (const auto& profile : profiles) {
      FakeProfile wrapped(profile.get());
      for (size_t i = 0; i < profile->windows.size(); ++i) engine.Tick(wrapped);
    }
  }
  void Minutes(int count) {
    for (int i = 0; i < count; ++i) Minute();
  }
  // How many minutes pass until another program is started (0: none within `limit`).
  int MinutesUntilARun(int limit) {
    const int before = started;
    for (int i = 1; i <= limit; ++i) {
      Minute();
      if (started > before) return i;
    }
    return 0;
  }
  // Gives the oldest waiting run of the entry `id` its result. False when none waits.
  bool Answer(const std::string& id, crescent::ScriptResult result) {
    for (auto it = runs.begin(); it != runs.end(); ++it) {
      if (it->id != id) continue;
      auto done = std::move(it->done);
      queue.Remove(it->number);
      queue.Next();  // as the runner: the one that has waited longest takes its place
      runs.erase(it);
      std::move(done).Run(std::move(result));
      return true;
    }
    return false;
  }
  size_t Waiting(const std::string& id) const {
    return static_cast<size_t>(std::ranges::count(runs, id, &FakeRun::id));
  }

  std::vector<std::unique_ptr<FakeProfileState>> profiles;
  std::vector<FakeRun> runs;  // started and not answered
  std::vector<FakeRun> refused;  // refused by the queue and not told yet
  config::ProgramQueue queue;
  std::vector<uint64_t> cancelled;
  std::vector<uint64_t> unless_started;
  uint64_t last_run = 0;
  int started = 0;
  std::string refusal;
  base::FilePath config_folder = base::FilePath(FILE_PATH_LITERAL("/nonexistent/config"));
  base::TimeTicks ticks = base::TimeTicks::Now();
  base::Time now = base::Time::FromSecondsSinceUnixEpoch(1'700'300'000);
  crescent::LiveFolderEngine engine{this};
};

// The entries the engine reads, and no earlier run.
void UseFile(const std::string& text) {
  crescent::ResetLiveRunStatesForTesting();
  crescent::LiveFolderFileEntries::Get().ResetForTesting();
  crescent::LiveFolderFileEntries::Get().SetResolvedForTesting(Entries(text));
}

const char kOne[] = "[live.review]\nname = \"Review\"\nspace = \"Work\"\nrun = [\"scripts/prs\"]\n";
const char kTwo[] = "[live.review]\nname = \"Review\"\nspace = \"Work\"\nrun = [\"scripts/prs\"]\n[live.reading]\nname = \"Reading\"\nspace = \"Home\"\nrun = [\"scripts/reading\"]\nevery = \"10m\"\n";

// An answer of a program: items of example.com, by name.
crescent::ScriptResult Lists(std::initializer_list<const char*> names) {
  std::string out;
  for (const char* name : names) out += (out.empty() ? "" : ",") + std::string("{\"title\":\"") + name + "\",\"url\":\"https://example.com/" + name + "\"}";
  return Exited(0, "[" + out + "]");
}
crescent::ScriptResult Cancelled() {
  crescent::ScriptResult result;
  result.cancelled = true;
  result.skipped = "cancelled";
  return result;
}

std::string FolderOf(FakeProfileState& profile, const std::string& entry) { return crescent::FolderOfLiveScript(profile.prefs.GetDict(crescent::kSidebarFoldersPref), entry); }
const base::DictValue* RecordIn(FakeProfileState& profile, const std::string& folder) { return crescent::FindSidebarFolder(profile.prefs.GetDict(crescent::kSidebarFoldersPref), folder); }
// The names (the last part of the address) of the pins a window holds, in order.
std::string Pins(const FakeWindowState* window) {
  std::string out;
  for (const FakeTab& tab : window->tabs) out += (out.empty() ? "" : " ") + tab.url.substr(tab.url.rfind('/') + 1);
  return out;
}
std::string IdentityOf(const FakeWindowState* window, const std::string& name) {
  for (const FakeTab& tab : window->tabs) {
    if (tab.url == "https://example.com/" + name) return tab.identity;
  }
  return std::string();
}
// The tabs of a window as text: each pin by its name, an ordinary tab with "-" before it, a pin outside `folder` with its folder's name after it.
std::string Held(const FakeWindowState* window, const std::string& folder) {
  std::string out;
  for (const FakeTab& tab : window->tabs) {
    out += (out.empty() ? "" : " ") + std::string(tab.pinned ? "" : "-") + tab.url.substr(tab.url.rfind('/') + 1);
    if (tab.pinned && tab.folder != folder) out += "@" + (tab.folder.empty() ? std::string("top") : tab.folder);
  }
  return out;
}
// The person unpins the item in this window, as window_pins.cc has it: the page there stays as an ordinary tab, as a copy that was opened does in another window; a copy that
// was never opened closes; the Profile keeps no pin; and the Live Folders are told.
void Unpin(FakeProfileState& profile, FakeWindowState* window, const std::string& name) {
  const std::string identity = IdentityOf(window, name);
  for (const auto& each : profile.windows) {
    std::erase_if(each->tabs, [&](const FakeTab& tab) { return each.get() != window && tab.identity == identity && !tab.open; });
    for (FakeTab& tab : each->tabs) {
      if (tab.identity != identity) continue;
      tab.pinned = false;
      tab.folder.clear();
    }
  }
  profile.kept.erase(identity);
  crescent::NoteLiveItemRemoved(&profile.prefs, identity);
}
// The person makes a pin of the tab, or moves the pin, in every window that has it: into the folder `folder` ("" for the top of its Space), which the Profile keeps.
void PinIn(FakeProfileState& profile, const std::string& identity, const std::string& folder) {
  std::string url;
  for (const auto& window : profile.windows) {
    for (FakeTab& tab : window->tabs) {
      if (tab.identity != identity) continue;
      tab.pinned = true;
      tab.folder = folder;
      url = tab.url;
    }
  }
  profile.kept[identity] = {identity, url, folder};
}
// The person closes the ordinary tab, in the window that has it.
void CloseTab(FakeWindowState* window, const std::string& name) {
  std::erase_if(window->tabs, [identity = IdentityOf(window, name)](const FakeTab& tab) { return tab.identity == identity; });
}

void OneRunServesEveryWindow() {
  UseFile(kOne);
  FakeBrowser browser;
  FakeProfileState& personal = browser.AddProfile("Personal", {"Home", "Work"});
  FakeWindowState* first = browser.AddWindow(personal);
  FakeWindowState* second = browser.AddWindow(personal);
  browser.Refresh(personal);
  browser.Refresh(personal);
  browser.Minutes(2);
  Check(browser.started == 1 && browser.Waiting("review") == 1, "one program run, whatever the number of windows");
  Check(!FolderOf(personal, "review").empty(), "the folder is made");
  Check(first->redraws > 0 && second->redraws > 0, "a folder newly made is drawn in every window of the Profile");
  const int before_first = first->redraws, before_second = second->redraws;
  Check(browser.Answer("review", Lists({"a", "b"})), "the program answers");
  CheckText(Pins(first), "a b", "the first window has the items");
  CheckText(Pins(second), "a b", "and the second");
  Check(!first->tabs.empty() && first->tabs[0].space == personal.space_ids.at("Work") && first->tabs[0].folder == FolderOf(personal, "review"), "the pins are in the folder's Space and folder");
  Check(first->redraws == before_first && second->redraws == before_second, "a good answer that changes no header draws nothing again");

  Check(browser.MinutesUntilARun(40) == 28, "the next run is `every` after the last one started (2 minutes have passed)");
  Check(browser.Answer("review", Lists({"a", "c"})), "it answers again");
  CheckText(Pins(first), "a c", "what left the list closes and what is new arrives, in the first window");
  CheckText(Pins(second), "a c", "and in the second");
  Check(personal.forgotten.size() == 1 && personal.forgotten[0].ends_with("/b"), "the Profile stops keeping the pin that left");

  // A title that changes reaches a pin that is not open, and not one that is.
  first->tabs[0].open = true;
  Check(browser.MinutesUntilARun(40) == 30, "and again after `every`");
  Check(browser.Answer("review", Exited(0, "[{\"title\":\"A again\",\"url\":\"https://example.com/a\"},{\"title\":\"C again\",\"url\":\"https://example.com/c\"}]")), "new titles");
  Check(first->tabs[0].title == "a" && first->tabs[1].title == "C again" && second->tabs[0].title == "A again", "an item that is not open takes the new title; one the person opened keeps the page's");
  Check(personal.retitled_pins.size() == 2, "and the Profile's kept pins take it");

  // An address the person's own pin holds is not added.
  personal.kept["mine"] = {"mine", "https://example.com/mine", FolderOf(personal, "review")};
  browser.RefreshNow(personal, FolderOf(personal, "review"));
  Check(browser.Answer("review", Lists({"a", "c", "mine"})), "Refresh Now runs a folder that is not due");
  CheckText(Pins(second), "a c", "the person's own page is not added again");
}

void AFailureKeepsTheItemsAndMarksEveryWindow() {
  UseFile(kOne);
  FakeBrowser browser;
  FakeProfileState& personal = browser.AddProfile("Personal", {"Work"});
  FakeWindowState* first = browser.AddWindow(personal);
  FakeWindowState* second = browser.AddWindow(personal);
  browser.Refresh(personal);
  browser.Answer("review", Lists({"a", "b"}));
  const std::string folder = FolderOf(personal, "review");
  const base::DictValue held = personal.prefs.GetDict(crescent::kSidebarFoldersPref).Clone();
  for (int failure = 1; failure <= 3; ++failure) {
    browser.RefreshNow(personal, folder);
    const int before = second->redraws;
    Check(browser.Answer("review", Exited(1, "")), "the program fails");
    CheckText(Pins(first), "a b", "a failure keeps the items");
    Check(personal.prefs.GetDict(crescent::kSidebarFoldersPref) == held, "and the folder's record");
    Check(browser.Notice(personal, folder).mark == (failure == 3), "the mark shows after the third failure in a row of a folder that loaded");
    Check((second->redraws > before) == (failure == 3), "and every window is drawn again when what the header says changes, not before");
  }
  browser.RefreshNow(personal, folder);
  const int before = second->redraws;
  browser.Answer("review", Lists({"a", "b"}));
  Check(!browser.Notice(personal, folder).mark && second->redraws > before, "the next success takes the mark away in every window");
}

void TheRetryTimesAreCountedFromTheRunsStart() {
  UseFile(kOne);
  FakeBrowser browser;
  FakeProfileState& personal = browser.AddProfile("Personal", {"Work"});
  browser.AddWindow(personal);
  browser.Refresh(personal);
  // Each program takes two minutes to fail. 5, 10 and 20 minutes after it started, then `every` (30), the next one starts.
  for (const int wait : {5, 10, 20, 30, 30}) {
    browser.Minutes(2);
    Check(browser.Answer("review", Exited(1, "")), "the program fails after two minutes");
    const int until = browser.MinutesUntilARun(60);
    Check(until == wait - 2, "the next try is " + std::to_string(wait) + " minutes after the run started: it came " + std::to_string(until + 2));
  }
  // A success: `every` after the run started.
  browser.Minutes(2);
  browser.Answer("review", Lists({"a"}));
  Check(browser.MinutesUntilARun(60) == 28, "after a success the next run is `every` after the last one started");
}

// The folder's live rows by name, in their order.
std::string LiveRows(FakeProfileState& profile, const FakeWindowState* window, const std::string& folder) {
  std::string out;
  for (const std::string& identity : crescent::LiveRowsOfFolder(profile.prefs.GetDict(crescent::kSidebarFoldersPref), folder)) {
    const auto tab = std::ranges::find(window->tabs, identity, &FakeTab::identity);
    out += (out.empty() ? "" : " ") + (tab == window->tabs.end() ? std::string("?") : tab->url.substr(tab->url.rfind('/') + 1));
  }
  return out;
}
std::vector<std::string> ClosedIn(FakeProfileState& profile, const std::string& folder) { return crescent::LiveClosedOf(*RecordIn(profile, folder)); }

void TheLiveRowsAreTheItemsNotClosedInTheProgramsOrder() {
  UseFile(kOne);
  FakeBrowser browser;
  FakeProfileState& personal = browser.AddProfile("Personal", {"Work"});
  FakeWindowState* first = browser.AddWindow(personal);
  browser.Refresh(personal);
  browser.Answer("review", Lists({"a", "b", "c"}));
  const std::string folder = FolderOf(personal, "review");
  CheckText(LiveRows(personal, first, folder), "a b c", "every item is a live row");
  browser.RefreshNow(personal, folder);
  browser.Answer("review", Lists({"c", "a", "b"}));
  CheckText(LiveRows(personal, first, folder), "c a b", "in the order of the latest answer");
  Unpin(personal, first, "a");
  CheckText(LiveRows(personal, first, folder), "c b", "a closed item is none");
  Check(crescent::LiveRowsOfFolder(personal.prefs.GetDict(crescent::kSidebarFoldersPref), "").empty() &&
            crescent::LiveRowsOfFolder(personal.prefs.GetDict(crescent::kSidebarFoldersPref), "no-such-folder").empty(),
        "no folder has none");
  // A feed folder's items are pins, as before.
  base::DictValue feed = RecordIn(personal, folder)->Clone();
  Check(!crescent::LiveRowsOf(feed).empty(), "the script folder's record has rows");
  feed.Remove(crescent::kLiveScriptKey);
  feed.Set(crescent::kLiveFeedKey, "https://example.com/feed");
  Check(crescent::LiveRowsOf(feed).empty(), "a feed folder has no live rows");
}

void KeepAsPinMakesTheRowThePersonsOwnPin() {
  UseFile(kOne);
  FakeBrowser browser;
  FakeProfileState& personal = browser.AddProfile("Personal", {"Work"});
  FakeWindowState* first = browser.AddWindow(personal);
  FakeWindowState* second = browser.AddWindow(personal);
  browser.Refresh(personal);
  browser.Answer("review", Lists({"a", "b", "c"}));
  const std::string folder = FolderOf(personal, "review");
  const std::string b = IdentityOf(first, "b");
  const int redraws = first->redraws;
  Check(browser.KeepAsPin(personal, first, "b"), "Keep as Pin on a live row");
  const std::string kept = IdentityOf(first, "b");
  Check(!kept.empty() && kept != b, "the pin has a new identity, as the person's own pins have");
  CheckText(Held(first, folder), "a c b", "it stays in the folder, after what was there");
  CheckText(Held(second, folder), "a c", "the other window's unopened copy of the row closes at once, before any pass");
  Pass(personal);
  CheckText(Held(second, folder), "a c b", "and the pass gives it the new pin");
  Check(IdentityOf(second, "b") == kept && personal.kept.contains(kept) && !personal.kept.contains(b), "every window and the Profile hold the new pin, not the old");
  Check(personal.dropped == std::vector<std::string>{b}, "the old identity is no pin any more");
  Check(ClosedIn(personal, folder) == std::vector<std::string>{b}, "and is closed");
  CheckText(LiveRows(personal, first, folder), "a c", "the kept row is no live row");
  Check(first->redraws > redraws, "the folder is drawn again");
  Check(!browser.KeepAsPin(personal, first, "b"), "a pin that is the person's is not kept again");

  for (int answer = 0; answer < 2; ++answer) {
    browser.RefreshNow(personal, folder);
    Check(browser.Answer("review", Lists({"a", "b", "c"})), "the program lists it still");
    CheckText(Held(first, folder), "a c b", "the address is not added again while the pin is there");
  }
  // The person removes the pin they kept: the program still does not give the address back.
  Unpin(personal, first, "b");
  CloseTab(first, "b");
  for (int answer = 0; answer < 2; ++answer) {
    browser.RefreshNow(personal, folder);
    Check(browser.Answer("review", Lists({"a", "b", "c"})), "the program answers after the pin is removed");
    CheckText(Held(first, folder), "a c", "nor after it, in the first window");
    CheckText(Held(second, folder), "a c", "and in the second");
  }
  FakeWindowState* later = browser.AddWindow(personal);
  browser.Fill(personal, later);
  CheckText(Pins(later), "a c", "a new window is not given it");

  // Only a live row can be kept.
  personal.kept["mine"] = {"mine", "https://example.com/mine", folder};
  first->tabs.push_back({"mine", "https://example.com/mine", "mine", folder, ""});
  Check(!browser.KeepAsPin(personal, first, "mine") && IdentityOf(first, "mine") == "mine", "a pin of the person's own is left as it is");
  FakeProfile wrapped(&personal);
  FakeWindow asked(&personal, first);
  Check(!browser.engine.KeepAsPin(wrapped, asked, asked.Tabs().size()), "a place past the window's tabs is no row");
}

// Keep as Pin while other windows have the page open, or nothing but the row: nothing is left pinned under the old identity, and nothing that reports it before the
// pass (a window still being brought back) makes it a pin again.
void KeepAsPinLeavesNoOldCopy() {
  UseFile(kOne);
  FakeBrowser browser;
  FakeProfileState& personal = browser.AddProfile("Personal", {"Work"});
  FakeWindowState* first = browser.AddWindow(personal);
  FakeWindowState* second = browser.AddWindow(personal);
  FakeWindowState* third = browser.AddWindow(personal);
  browser.Refresh(personal);
  browser.Answer("review", Lists({"a", "b", "c"}));
  const std::string folder = FolderOf(personal, "review");
  const std::string b = IdentityOf(first, "b");
  const FakeTab row = first->tabs[1];
  second->tabs[1].open = true;
  std::erase_if(third->tabs, [&b](const FakeTab& tab) { return tab.identity != b; });
  const auto pinned_old = [&b](const FakeWindowState* window) {
    return std::ranges::any_of(window->tabs, [&b](const FakeTab& tab) { return tab.pinned && tab.identity == b; });
  };
  Check(browser.KeepAsPin(personal, first, "b"), "Keep as Pin while another window has the page open");
  CheckText(Held(second, folder), "a -b c", "the open page stays there as an ordinary tab");
  CheckText(Held(third, folder), "-b", "a window that has nothing else keeps it as an ordinary tab");
  Check(!pinned_old(first) && !pinned_old(second) && !pinned_old(third), "no window holds a pin under the old identity");
  Check(IdentityOf(second, "b") != b && IdentityOf(third, "b") != b, "nor a tab under it");

  // A window that comes back before the pass brings the old pin, and the person renames it: the report of that does not take the place of the waiting "gone".
  FakeWindowState* restored = browser.AddWindow(personal);
  restored->tabs.push_back(row);
  Report(personal, restored, b, crescent::PinChangeKind::kPin);
  restored->tabs.back().name = "Mine";
  Report(personal, restored, b, crescent::PinChangeKind::kEdit);
  Pass(personal);
  Check(!pinned_old(first) && !pinned_old(second) && !pinned_old(third) && !pinned_old(restored), "the old identity does not come back");
  Check(!personal.kept.contains(b), "and the Profile does not keep it");
  CheckText(Held(first, folder), "a c b", "the window where it was kept has the new pin once");
  CheckText(Held(second, folder), "a -b c b", "the window with the page open has its tab and the new pin");
  CheckText(Held(third, folder), "-b b", "and so has the window that had nothing else");
}

// Remove gives a window that would be left empty a tab, only for the tabs it closes and only when it does remove.
void RemoveMakesRoomOnlyForWhatItCloses() {
  UseFile(kOne);
  FakeBrowser browser;
  FakeProfileState& personal = browser.AddProfile("Personal", {"Work"});
  FakeWindowState* first = browser.AddWindow(personal);
  FakeWindowState* second = browser.AddWindow(personal);
  FakeWindowState* third = browser.AddWindow(personal);
  browser.Refresh(personal);
  browser.Answer("review", Lists({"a", "b"}));
  const std::string folder = FolderOf(personal, "review");
  const std::string b = IdentityOf(first, "b");
  second->tabs[1].folder.clear();  // taken out of the folder there: not a tab Remove closes
  std::erase_if(third->tabs, [&b](const FakeTab& tab) { return tab.identity != b; });
  const base::DictValue before = personal.prefs.GetDict(crescent::kSidebarFoldersPref).Clone();
  personal.prefs.SetManagedPref(crescent::kSidebarFoldersPref, base::Value(before.Clone()));
  Check(!browser.Remove(personal, folder, b), "Remove does nothing while the folders cannot be written");
  Check(first->made_room.empty() && third->made_room.empty(), "and no window is given a tab for it");
  CheckText(Held(third, folder), "b", "nor loses one");
  personal.prefs.RemoveManagedPref(crescent::kSidebarFoldersPref);
  Check(browser.Remove(personal, folder, b), "Remove once they can");
  Check(first->made_room == std::vector<size_t>{1} && third->made_room == std::vector<size_t>{1}, "the windows that lose a tab are asked for room");
  Check(second->made_room.empty(), "a window whose copy was taken out of the folder is not");
  CheckText(Held(first, folder), "a", "the row goes");
  CheckText(Held(second, folder), "a b@top", "the tab taken out of the folder stays");
  CheckText(Held(third, folder), "-about:blank", "the window that had only the row has a tab");
}

void RemoveClosesTheRowAndKeepsItAway() {
  UseFile(kOne);
  FakeBrowser browser;
  FakeProfileState& personal = browser.AddProfile("Personal", {"Work"});
  FakeWindowState* first = browser.AddWindow(personal);
  FakeWindowState* second = browser.AddWindow(personal);
  browser.Refresh(personal);
  browser.Answer("review", Lists({"a", "b", "c"}));
  const std::string folder = FolderOf(personal, "review");
  const std::string b = IdentityOf(first, "b");
  second->tabs[1].open = true;
  Check(browser.Remove(personal, folder, b), "Remove on a live row");
  CheckText(Held(first, folder), "a c", "the row goes");
  CheckText(Held(second, folder), "a c", "and its tab in the other window, opened or not; nothing is left as an ordinary tab");
  Check(ClosedIn(personal, folder) == std::vector<std::string>{b}, "its identity is closed");
  Check(personal.forgotten == std::vector<std::string>{b} && personal.dropped.empty(), "the Profile stops keeping it, and it is no unpin");
  Check(!browser.Remove(personal, folder, b), "what is removed is no live row any more");
  for (int answer = 0; answer < 2; ++answer) {
    browser.RefreshNow(personal, folder);
    Check(browser.Answer("review", Lists({"a", "b", "c"})), "the program lists it still");
    CheckText(Held(first, folder), "a c", "it is not added again");
  }
  FakeWindowState* later = browser.AddWindow(personal);
  browser.Fill(personal, later);
  CheckText(Pins(later), "a c", "a new window is not given it");
  Check(!browser.Remove(personal, "no-such-folder", IdentityOf(first, "a")), "a row is removed from the folder that holds it");
  // Once the program drops it, listing it again makes a new item.
  browser.RefreshNow(personal, folder);
  browser.Answer("review", Lists({"a", "c"}));
  browser.RefreshNow(personal, folder);
  browser.Answer("review", Lists({"a", "b", "c"}));
  CheckText(Pins(first), "a c b", "listed again after it left the list, it is a new item");
}

void AnItemThePersonClosedStaysClosed() {
  UseFile(kOne);
  FakeBrowser browser;
  FakeProfileState& personal = browser.AddProfile("Personal", {"Work"});
  FakeWindowState* first = browser.AddWindow(personal);
  browser.Refresh(personal);
  browser.Answer("review", Lists({"a", "b", "c"}));
  const std::string folder = FolderOf(personal, "review");
  const std::string b = IdentityOf(first, "b");
  Unpin(personal, first, "b");
  Check(crescent::LiveClosedOf(*RecordIn(personal, folder)) == std::vector<std::string>{b}, "the folder's record keeps what the person closed");

  // A window opened later, and the browser after a restart, are not given it.
  FakeWindowState* later = browser.AddWindow(personal);
  browser.Fill(personal, later);
  CheckText(Pins(later), "a c", "a new window is not given the closed item");
  crescent::ResetLiveRunStatesForTesting();
  FakeBrowser restarted;
  FakeProfileState& again = restarted.AddProfile("Personal", {"Work"});
  again.prefs.SetDict(crescent::kWorkspaceRegistryPref, personal.prefs.GetDict(crescent::kWorkspaceRegistryPref).Clone());
  again.prefs.SetDict(crescent::kSidebarFoldersPref, personal.prefs.GetDict(crescent::kSidebarFoldersPref).Clone());
  FakeWindowState* window = restarted.AddWindow(again);
  restarted.Fill(again, window);
  CheckText(Pins(window), "a c", "nor is a window after a restart");

  // While the program lists it, it stays closed; the tab the person kept is left alone when the item leaves the list.
  browser.RefreshNow(personal, folder);
  browser.Answer("review", Lists({"a", "b", "c"}));
  CheckText(Pins(later), "a c", "an answer that still lists it does not bring it back");
  browser.RefreshNow(personal, folder);
  browser.Answer("review", Lists({"a", "c"}));
  CheckText(Pins(first), "a b c", "the tab the person unpinned is theirs: leaving the list does not close it");
  Check(personal.forgotten.empty(), "and nothing is forgotten for it");
  Check(RecordIn(personal, folder)->Find(crescent::kLiveClosedKey) == nullptr, "an item that left the list is no longer remembered as closed");
  CloseTab(first, "b");
  browser.RefreshNow(personal, folder);
  browser.Answer("review", Lists({"a", "b", "c"}));
  CheckText(Pins(later), "a c b", "listed again with the person's tab gone, it is a new item");

  // What the fill closes itself (an item that left the answer) is not the person's close, and it closes nothing that stays listed.
  browser.RefreshNow(personal, folder);
  browser.Answer("review", Exited(0, "[{\"title\":\"A again\",\"url\":\"https://example.com/a\"},{\"title\":\"c\",\"url\":\"https://example.com/c\"}]"));
  CheckText(Pins(later), "a c", "the item that left closes");
  Check(RecordIn(personal, folder)->Find(crescent::kLiveClosedKey) == nullptr, "an item the fill closed is not recorded as closed");
  // A pin that is no live item records nothing.
  const base::DictValue before = personal.prefs.GetDict(crescent::kSidebarFoldersPref).Clone();
  crescent::NoteLiveItemRemoved(&personal.prefs, "some-other-pin");
  Check(personal.prefs.GetDict(crescent::kSidebarFoldersPref) == before, "a pin that is no item of a Live Folder changes nothing");
}

void ADeletedFolderIsNotMadeAgainByTheEngine() {
  UseFile(kTwo);
  FakeBrowser browser;
  FakeProfileState& personal = browser.AddProfile("Personal", {"Home", "Work"});
  browser.AddWindow(personal);
  browser.Refresh(personal);
  // Delete Folder.
  {
    base::DictValue folders = personal.prefs.GetDict(crescent::kSidebarFoldersPref).Clone();
    const std::string review = crescent::FolderOfLiveScript(folders, "review");
    const std::vector<std::string> going = crescent::LiveScriptIdsOfFolders(folders, {review});
    crescent::DeleteSidebarFolder(folders, personal.prefs.GetDict(crescent::kWorkspaceRegistryPref), review);
    personal.prefs.SetDict(crescent::kSidebarFoldersPref, std::move(folders));
    crescent::DismissLiveScripts(&personal.prefs, going);
  }
  browser.Refresh(personal);
  browser.Minutes(12);
  Check(FolderOf(personal, "review").empty(), "a deleted folder is not made again");
  // Delete Space: the ids are read before the Space's folders go.
  {
    const base::DictValue& folders = personal.prefs.GetDict(crescent::kSidebarFoldersPref);
    CheckText(Joined(crescent::LiveScriptIdsOfSpace(folders, personal.space_ids.at("Home"))), "reading", "a Space's script folders name their entries");
    Check(crescent::LiveScriptIdsOfSpace(folders, personal.space_ids.at("Work")).empty(), "and only that Space's");
    crescent::DismissLiveScripts(&personal.prefs, crescent::LiveScriptIdsOfSpace(folders, personal.space_ids.at("Home")));
    Check(crescent::IsLiveScriptDismissed(personal.prefs.GetList(crescent::kLiveScriptDismissedPref), "reading"), "they are dismissed");
  }
  // The Space menu's Live Folders asks for it again: the folder is made and run at once.
  const size_t waiting = browser.Waiting("review");
  {
    FakeProfile wrapped(&personal);
    browser.engine.MakeScriptFolder(wrapped, "review");
  }
  Check(!FolderOf(personal, "review").empty() && browser.Waiting("review") == waiting + 1, "asked for, the folder is made and its program run");
}

void AWindowClosingWhileAnotherStays() {
  UseFile(kOne);
  FakeBrowser browser;
  FakeProfileState& personal = browser.AddProfile("Personal", {"Work"});
  FakeWindowState* first = browser.AddWindow(personal);
  FakeWindowState* second = browser.AddWindow(personal);
  browser.Refresh(personal);
  browser.CloseWindow(personal, first);
  Check(browser.cancelled.empty(), "nothing is cancelled while the Profile has a window");
  Check(browser.Answer("review", Lists({"a"})), "the program answers");
  CheckText(Pins(second), "a", "the answer goes to the window that stays");
  browser.Minutes(3);
  Check(browser.started == 1, "and the program is not run a second time");
}

void TheLastWindowClosingCancelsTheRuns() {
  UseFile(kTwo);
  FakeBrowser browser;
  FakeProfileState& personal = browser.AddProfile("Personal", {"Home", "Work"});
  FakeProfileState& work = browser.AddProfile("Office", {"Work"});
  FakeWindowState* window = browser.AddWindow(personal);
  browser.AddWindow(work);
  browser.Refresh(personal);
  browser.Refresh(work);
  Check(browser.runs.size() == 3, "two programs of one Profile and one of the other");
  std::vector<uint64_t> theirs;
  for (const FakeRun& run : browser.runs) {
    if (theirs.size() < 2) theirs.push_back(run.number);
  }
  const std::string review = FolderOf(personal, "review");
  browser.CloseWindow(personal, window);
  Check(browser.cancelled == std::vector<uint64_t>({theirs[1], theirs[0]}), "the last window cancels its Profile's runs, the newest first, and no other's");
  Check(browser.Answer("review", Cancelled()) && browser.Answer("reading", Cancelled()), "the runner answers them");
  const crescent::LiveRunState* state = crescent::FindLiveRunState(review);
  Check(state && state->schedule.failures == 0 && !state->schedule.running && state->ran.is_null() && state->failure.empty(), "nothing is recorded for them");
  browser.Minutes(5);
  Check(browser.started == 3, "no program starts with no window");
  browser.AddWindow(personal);
  browser.Refresh(personal);
  Check(browser.Waiting("review") == 2 && browser.Waiting("reading") == 1, "a window opened again runs them at once (the other Profile's review still waits)");
  // An answer that comes after the windows are gone, before the runner was told, records nothing either.
  browser.runs.erase(browser.runs.begin());  // the other Profile's
  personal.windows.clear();
  Check(browser.Answer("review", Exited(1, "")), "an answer with no window left");
  state = crescent::FindLiveRunState(review);
  Check(state && state->schedule.failures == 0 && !state->schedule.running && state->ran.is_null(), "is not a failure");
}

void APrivateWindowRunsNothing() {
  UseFile(kOne);
  FakeBrowser browser;
  FakeProfileState& incognito = browser.AddProfile("Personal", {"Work"});
  incognito.is_private = true;
  FakeWindowState* window = browser.AddWindow(incognito);
  browser.Refresh(incognito);
  browser.Minutes(11);
  {
    FakeProfile wrapped(&incognito);
    browser.engine.MakeScriptFolder(wrapped, "review");
  }
  Check(browser.started == 0 && FolderOf(incognito, "review").empty(), "a private window makes no folder and runs no program");
  // Even with a Live Folder in its values, it runs nothing and fills nothing.
  base::DictValue folders;
  crescent::EnsureLiveScriptFolders(Entries(kOne).entries, "Personal", base::ListValue(), incognito.prefs.GetDict(crescent::kWorkspaceRegistryPref), folders, nullptr);
  folders.FindList("folders")->front().GetDict().Set(kLiveItemsKey, base::ListValue().Append(base::DictValue().Set("id", "x").Set("url", "https://example.com/x").Set("title", "x")));
  incognito.prefs.SetDict(crescent::kSidebarFoldersPref, std::move(folders));
  browser.RefreshNow(incognito, FolderOf(incognito, "review"));
  browser.Fill(incognito, window);
  Check(browser.started == 0 && window->tabs.empty(), "nothing is run or filled in it");
}

void TheFirstLookRunsWhatWasDueBeforeIt() {
  UseFile(kOne);
  FakeBrowser browser;
  // The runner has not been told the switch yet when the first window's folders are looked at.
  browser.refusal = config::kProgramsSwitchMessage;
  FakeProfileState& personal = browser.AddProfile("Personal", {"Work"});
  browser.AddWindow(personal);
  browser.Refresh(personal);
  Check(browser.started == 0, "a folder looked at before the switch is read runs nothing");
  const std::string review = FolderOf(personal, "review");
  const std::u16string off = base::UTF8ToUTF16(std::string("Not updating: ") + config::kProgramsSwitchMessage);
  Check(browser.Notice(personal, review).tooltip == off, "and says the switch is off");
  browser.refusal.clear();
  browser.engine.SwitchChanged();  // the first look finds it on
  Check(browser.started == 1, "the first look that finds the switch on runs the folder that was due");
  browser.Answer("review", Lists({"a"}));
  Check(browser.Notice(personal, review).tooltip.find(u"Run my programs") == std::u16string::npos, "and the folder no longer names the switch");
  browser.Minute();
  browser.engine.SwitchChanged();
  Check(browser.started == 1, "and a look that finds no change runs nothing");
}

void TheFirstLookMakesNothingElseDue() {
  UseFile(kOne);
  FakeBrowser browser;
  FakeProfileState& personal = browser.AddProfile("Personal", {"Work"});
  browser.AddWindow(personal);
  // The runner knew the switch was on before the first look reached the engine.
  browser.Refresh(personal);
  Check(browser.started == 1, "a folder runs when the switch is on");
  browser.Answer("review", Lists({"a"}));
  browser.Minute();
  browser.engine.SwitchChanged();  // the first look
  Check(browser.started == 1, "a first look that finds the switch on does not run a folder that ran a minute ago");
}

void TheFirstLookWaitsForTheFile() {
  UseFile(kOne);
  FakeBrowser browser;
  FakeProfileState& personal = browser.AddProfile("Personal", {"Work"});
  FakeWindowState* window = browser.AddWindow(personal);
  browser.Refresh(personal);
  browser.Answer("review", Lists({"a"}));
  Check(!FolderOf(personal, "review").empty(), "the folder is made");
  // At a start, before the config service's first notice: the file has not been read.
  crescent::LiveFolderFileEntries::Get().ResetForTesting();
  Check(!crescent::LiveFolderFileEntries::Get().loaded(), "the entries are not read yet");
  const int redraws = window->redraws;
  browser.engine.SwitchChanged();  // the first look
  Check(window->redraws == redraws, "a first look before the file is read draws no folder again (no entry is said to be missing)");
  crescent::LiveFolderFileEntries::Get().SetResolvedForTesting(Entries(kOne));
  Check(crescent::LiveFolderFileEntries::Get().loaded(), "once read, the entries are loaded");
}

void TheSwitchTurningOnRunsWhatWaited() {
  UseFile(kTwo);
  FakeBrowser browser;
  browser.refusal = config::kProgramsSwitchMessage;
  FakeProfileState& personal = browser.AddProfile("Personal", {"Home", "Work"});
  FakeProfileState& office = browser.AddProfile("Office", {"Work"});
  FakeWindowState* window = browser.AddWindow(personal);
  browser.AddWindow(office);
  browser.engine.SwitchChanged();  // the first look, at the first window
  browser.Refresh(personal);
  browser.Refresh(office);
  browser.Minutes(90);
  Check(browser.started == 0, "nothing runs while the switch is off");
  const std::string review = FolderOf(personal, "review");
  const crescent::LiveRunState* state = crescent::FindLiveRunState(review);
  Check(!state || state->schedule.failures == 0, "and that is no failure");
  const crescent::LiveFolderNotice off = browser.Notice(personal, review);
  Check(!off.mark && off.tooltip == base::UTF8ToUTF16(std::string("Not updating: ") + config::kProgramsSwitchMessage), "the folder says why, with no mark");
  Check(window->redraws > 0, "and is drawn with those words");
  browser.refusal.clear();
  browser.engine.SwitchChanged();
  Check(browser.started == 3, "turned on, every script folder of every Profile with a window runs at once");
  browser.Answer("review", Lists({"a"}));
  browser.Answer("reading", Lists({"b"}));
  browser.Answer("review", Lists({"a"}));
  // Off and on again a minute after a good run: due at once all the same.
  browser.Minute();
  browser.refusal = config::kProgramsSwitchMessage;
  browser.engine.SwitchChanged();
  Check(browser.started == 3, "turning it off starts nothing");
  browser.Minute();
  browser.refusal.clear();
  browser.engine.SwitchChanged();
  Check(browser.started == 6, "on again, they run without waiting for `every`");
  browser.engine.SwitchChanged();
  Check(browser.started == 6, "a look that finds no change runs nothing");
  // A run the runner refused because the switch went off is not a failure.
  crescent::ScriptResult refused;
  refused.skipped = config::kProgramsSwitchMessage;
  browser.Answer("review", refused);
  state = crescent::FindLiveRunState(review);
  Check(state && state->schedule.failures == 0 && !state->schedule.running, "a refusal for the switch is no failure");
}

void AnEntryThatChangesIsRunAtOnce() {
  UseFile(kOne);
  FakeBrowser browser;
  FakeProfileState& personal = browser.AddProfile("Personal", {"Home", "Work"});
  FakeWindowState* window = browser.AddWindow(personal);
  browser.Refresh(personal);
  browser.Answer("review", Exited(1, ""));
  const auto change = [&](const std::string& text) {
    crescent::LiveFolderFileEntries::Get().SetResolvedForTesting(Entries(text));
    browser.Minute();
    browser.Refresh(personal);  // the file's subscribers do this
  };
  change("[live.review]\nname = \"Reviews\"\nspace = \"Work\"\nrun = [\"scripts/prs\"]\n");
  Check(browser.started == 1, "a new name runs nothing early");
  change("[live.review]\nname = \"Reviews\"\nspace = \"Work\"\nrun = [\"scripts/prs\"]\nevery = \"1h\"\n");
  Check(browser.started == 1, "nor does a new `every`");
  change("[live.review]\nname = \"Review\"\nspace = \"Work\"\nrun = [\"scripts/prs\", \"--mine\"]\n");
  Check(browser.started == 2 && browser.Waiting("review") == 1, "a changed `run` runs the entry at once, also while it waits to try again");
  const std::string review = FolderOf(personal, "review");
  const crescent::LiveRunState* state = crescent::FindLiveRunState(review);
  Check(state && state->schedule.failures == 0, "and the earlier failure is forgotten");
  // The entry changes while its program runs: that answer is the old entry's.
  crescent::LiveFolderFileEntries::Get().SetResolvedForTesting(Entries("[live.review]\nname = \"Review\"\nspace = \"Work\"\nrun = [\"scripts/other\"]\n"));
  Check(browser.Answer("review", Lists({"old"})), "the old program answers");
  Check(window->tabs.empty(), "its items are not taken");
  Check(browser.started == 3 && browser.runs.size() == 1 && browser.runs[0].argv == std::vector<std::string>{"scripts/other"}, "and the new program is run");
  crescent::LiveFolderFileEntries::Get().SetResolvedForTesting(Entries("[live.review]\nname = \"Review\"\nspace = \"Work\"\nrun = [\"scripts/other\"]\nsecrets = [\"KEY\"]\n"));
  Check(browser.Answer("review", Lists({"old"})) && window->tabs.empty(), "an entry that now names a secret is another one too");
  Check(browser.runs.size() == 1 && browser.runs[0].secrets == std::vector<std::string>{"KEY"}, "and its program is run with that name");
  // The same words, and now it is local/live-folders.toml that has them.
  config::LiveFoldersResolved local = Entries("[live.review]\nname = \"Review\"\nspace = \"Work\"\nrun = [\"scripts/other\"]\nsecrets = [\"KEY\"]\n");
  for (config::LiveFolderEntry& entry : local.entries) entry.file = config::kLocalLiveFoldersFileName;
  crescent::LiveFolderFileEntries::Get().SetResolvedForTesting(std::move(local));
  Check(browser.Answer("review", Lists({"old"})) && window->tabs.empty(), "an entry that the other file declares is another one too");
  Check(browser.runs.size() == 1 && browser.runs[0].declared_in == browser.config_folder.AppendASCII(config::kLocalLiveFoldersFileName), "and its program is run as that file declares it");
}

void TheFullPassMakesAFolderWhoseSpaceCame() {
  UseFile(kTwo);
  FakeBrowser browser;
  FakeProfileState& personal = browser.AddProfile("Personal", {"Work"});
  browser.AddWindow(personal);
  browser.Refresh(personal);
  base::DictValue registry = personal.prefs.GetDict(crescent::kWorkspaceRegistryPref).Clone();
  registry.FindList("spaces")->Append(base::DictValue().Set("id", base::Uuid::GenerateRandomV4().AsLowercaseString()).Set("name", "Home"));
  personal.prefs.SetDict(crescent::kWorkspaceRegistryPref, std::move(registry));
  browser.Minutes(4);
  Check(FolderOf(personal, "reading").empty(), "a tick in between does not look for folders to make");
  browser.Minute();
  Check(!FolderOf(personal, "reading").empty() && browser.Waiting("reading") == 1, "within five minutes the folder is made and run");
}

void AFeedFolder() {
  UseFile("");
  FakeBrowser browser;
  FakeProfileState& personal = browser.AddProfile("Personal", {"Work"});
  FakeWindowState* first = browser.AddWindow(personal);
  base::DictValue folders;
  const std::optional<std::string> folder = crescent::CreateSidebarFolder(folders, personal.prefs.GetDict(crescent::kWorkspaceRegistryPref), personal.space_ids.at("Work"),
                                                                          base::UTF8ToUTF16(std::string(crescent::kLiveFeedPlaceholderName)));
  CHECK(folder.has_value());
  folders.FindList("folders")->front().GetDict().Set(crescent::kLiveFeedKey, "https://example.com/feed.xml");
  personal.prefs.SetDict(crescent::kSidebarFoldersPref, std::move(folders));
  const auto answer = [&personal](std::initializer_list<const char*> names) {
    crescent::LiveFeedAnswer feed{"News", {}};
    for (const char* name : names) feed.items.push_back({std::string("https://example.com/") + name, name});
    auto done = std::move(personal.fetches.front().done);
    personal.fetches.erase(personal.fetches.begin());
    std::move(done).Run(std::move(feed));
  };
  browser.Refresh(personal);
  Check(personal.fetches.size() == 1 && personal.fetches[0].address == "https://example.com/feed.xml", "the feed is read");
  answer({"a", "b"});
  CheckText(Pins(first), "a b", "its items become pins");
  CheckText(*RecordIn(personal, *folder)->FindString("name"), "News", "a new folder takes the feed's name");
  Unpin(personal, first, "a");
  FakeWindowState* later = browser.AddWindow(personal);
  browser.Fill(personal, later);
  CheckText(Pins(later), "b", "an item the person closed stays closed in a feed folder too");
  // A feed that cannot be read: tried again 5 minutes after the try started, and nothing changes.
  browser.RefreshNow(personal, *folder);
  std::move(personal.fetches.front().done).Run(std::nullopt);
  personal.fetches.clear();
  CheckText(Pins(later), "b", "a feed that cannot be read changes nothing");
  browser.Minutes(4);
  Check(personal.fetches.empty(), "not tried again before 5 minutes");
  browser.Minute();
  Check(personal.fetches.size() == 1, "tried again after 5 minutes");
  answer({"b"});
  Check(RecordIn(personal, *folder)->Find(crescent::kLiveClosedKey) == nullptr, "what left the feed is forgotten");

  // The control channel hides a folder name that is the feed's title without tabs.read, so the folder says which its name is.
  const auto from_feed = [&] { return crescent::IsSidebarFolderNameFromFeed(*RecordIn(personal, *folder)); };
  const auto read_again = [&] {
    browser.RefreshNow(personal, *folder);
    answer({"b"});
  };
  const auto change = [&](base::FunctionRef<void(base::DictValue&)> edit) {
    base::DictValue changed = personal.prefs.GetDict(crescent::kSidebarFoldersPref).Clone();
    edit(changed);
    personal.prefs.SetDict(crescent::kSidebarFoldersPref, std::move(changed));
  };
  const auto forget = [&] { change([](base::DictValue& data) { data.FindList("folders")->front().GetDict().Remove(crescent::kNameFromFeedKey); }); };
  const auto give_name = [&](const std::u16string& name) {
    change([&](base::DictValue& data) { CHECK(crescent::RenameSidebarFolder(data, personal.prefs.GetDict(crescent::kWorkspaceRegistryPref), *folder, name)); });
  };
  Check(from_feed(), "the feed's name is recorded as the feed's");
  forget();
  Check(!from_feed(), "a folder an earlier build named says nothing");
  read_again();
  Check(from_feed(), "until its feed is read again");
  // A link writes the folders anew from what the Hub has: the record stays with the folder.
  const base::DictValue linked = crescent::NewSyncedSidebarFolderKeeping(personal.prefs.GetDict(crescent::kSidebarFoldersPref), *folder, "News",
                                                                       personal.space_ids.at("Work"), "");
  Check(crescent::IsSidebarFolderNameFromFeed(linked), "a link write keeps it");
  give_name(u"Mine");
  Check(!from_feed(), "a renamed folder has the person's name");
  read_again();
  Check(!from_feed() && *RecordIn(personal, *folder)->FindString("name") == "Mine", "and keeps it when the feed is read");
  // An earlier build's name that is no longer the feed's title cannot be told from the person's.
  forget();
  give_name(u"Old news");
  read_again();
  Check(!from_feed(), "a name the feed no longer has is not taken for the feed's");
}

// The kept pin of an identity: its folder, or "-" when the Profile keeps none.
std::string KeptIn(const FakeProfileState& profile, const std::string& identity) {
  const auto found = profile.kept.find(identity);
  return found == profile.kept.end() ? "-" : found->second.folder;
}

// The program lists x, the person unpins it, it leaves the list, comes back and leaves again: the tab the person kept is theirs all along.
void AnItemListedAgainLeavesThePersonsTab() {
  UseFile(kOne);
  FakeBrowser browser;
  FakeProfileState& personal = browser.AddProfile("Personal", {"Work"});
  FakeWindowState* first = browser.AddWindow(personal);
  FakeWindowState* second = browser.AddWindow(personal);
  browser.Refresh(personal);
  browser.Answer("review", Lists({"x", "y"}));
  const std::string folder = FolderOf(personal, "review");
  const std::string x = IdentityOf(first, "x");
  Unpin(personal, first, "x");
  CheckText(Held(first, folder), "-x y", "the person keeps the page as a tab");
  CheckText(Held(second, folder), "y", "and the other window's copy goes");
  const auto answer = [&](std::initializer_list<const char*> names) {
    browser.RefreshNow(personal, folder);
    Check(browser.Answer("review", Lists(names)), "the program answers");
  };
  answer({"y"});
  CheckText(Held(first, folder), "-x y", "x leaving the list leaves the tab");
  answer({"x", "y"});
  CheckText(Held(first, folder), "-x y", "x listed again while the person has the tab: the window that has it is given no pin");
  CheckText(Held(second, folder), "y", "and neither is any other");
  // It left the list above, so it was forgotten: listed again it is an address the folder does not hold.
  CheckText(StoredIds(*RecordIn(personal, folder)), IdentityOf(first, "y"), "it is not stored as an item, so nothing marks the person's page as the program's");
  answer({"y"});
  CheckText(Held(first, folder), "-x y", "x leaving again closes nothing of the person's");
  CheckText(Held(second, folder), "y", "in any window");
  Check(personal.forgotten.empty(), "and nothing is forgotten for it");

  // The person's tab goes: listed again, x is the folder's again.
  CloseTab(first, "x");
  answer({"x", "y"});
  CheckText(Held(first, folder), "y x", "with the tab gone, x is added again in the first window");
  CheckText(Held(second, folder), "y x", "and in the second");
  Check(IdentityOf(first, "x") == x, "with the same identity");
}

// The same, with the person pinning the page again outside the folder: their pin is never closed, forgotten, retitled or kept as an item.
void APinMadeAgainOutsideTheFolderIsThePersons() {
  UseFile(kOne);
  FakeBrowser browser;
  FakeProfileState& personal = browser.AddProfile("Personal", {"Work"});
  FakeWindowState* first = browser.AddWindow(personal);
  FakeWindowState* second = browser.AddWindow(personal);
  browser.Refresh(personal);
  browser.Answer("review", Lists({"x", "y"}));
  const std::string folder = FolderOf(personal, "review");
  const std::string x = IdentityOf(first, "x");
  const auto answer = [&](const std::string& json) {
    browser.RefreshNow(personal, folder);
    Check(browser.Answer("review", Exited(0, json)), "the program answers");
  };
  const std::string both = R"([{"title":"x","url":"https://example.com/x"},{"title":"y","url":"https://example.com/y"}])";
  const std::string renamed = R"([{"title":"X again","url":"https://example.com/x"},{"title":"y","url":"https://example.com/y"}])";
  const std::string only_y = R"([{"title":"y","url":"https://example.com/y"}])";
  // Unpinned, gone from the list, pinned at the top of the Space, listed again, gone again.
  Unpin(personal, first, "x");
  answer(only_y);
  PinIn(personal, x, "");
  CheckText(Held(first, folder), "x@top y", "the person's pin, outside the folder");
  answer(renamed);
  CheckText(Held(first, folder), "x@top y", "listed again: the window with the person's pin is given no other");
  CheckText(Held(second, folder), "y", "no other window is given one");
  CheckText(first->tabs[0].title, "x", "and the person's pin is not retitled");
  CheckText(StoredIds(*RecordIn(personal, folder)), IdentityOf(first, "y"), "nor kept as an item");
  answer(only_y);
  CheckText(Held(first, folder), "x@top y", "leaving the list, the person's pin stays");
  Check(personal.forgotten.empty() && KeptIn(personal, x) == "", "and the Profile keeps it");

  // Listed, unpinned and pinned again outside while the program still lists it: the stored item is given up, and stays closed.
  CloseTab(first, "x");
  personal.kept.erase(x);
  answer(both);
  CheckText(Held(second, folder), "y x", "(x is an item again)");
  Unpin(personal, second, "x");
  Check(crescent::LiveClosedOf(*RecordIn(personal, folder)) == std::vector<std::string>{x}, "the unpin is recorded");
  PinIn(personal, x, "");
  answer(renamed);
  CheckText(StoredIds(*RecordIn(personal, folder)), x + " " + IdentityOf(first, "y"), "a stored item the person pinned elsewhere stays stored");
  CheckText(second->tabs.back().title, "x", "their pin keeps its title");
  Check(crescent::LiveClosedOf(*RecordIn(personal, folder)) == std::vector<std::string>{x}, "and it stays closed while it is listed");
  answer(only_y);
  CheckText(Held(second, folder), "y x@top", "leaving the list closes nothing of the person's");
  Check(personal.forgotten.empty(), "and forgets nothing");
  Check(RecordIn(personal, folder)->Find(crescent::kLiveClosedKey) == nullptr, "what left the list is no longer remembered");

  // Unpinned, and the tab closed while it is still listed: it is not given back.
  CloseTab(second, "x");
  personal.kept.erase(x);
  answer(both);
  Unpin(personal, second, "x");
  answer(both);
  CloseTab(second, "x");
  answer(both);
  CheckText(Held(second, folder), "y", "what the person closed is not given back while it is listed, also after they held it");
  CheckText(Held(first, folder), "y", "in any window");

  // A pin outside the folder that no window shows is the person's too: the Profile keeps it.
  personal.kept[x] = {x, "https://example.com/x", ""};
  answer(only_y);
  answer(both);
  CheckText(Held(first, folder), "y", "a pin no window shows is not listed as an item");
  CheckText(StoredIds(*RecordIn(personal, folder)), IdentityOf(first, "y"), "nor kept as one");
  answer(only_y);
  Check(personal.forgotten.empty() && personal.kept.contains(x), "and is not forgotten when it leaves the list");
}

// A pin the person moves out of the folder, and whose address leaves the list without being listed again in between, stays; so does a page that is no longer a pin; and
// nothing is closed for an address the person holds somewhere.
void APinMovedOutOfTheFolderStays() {
  UseFile(kOne);
  FakeBrowser browser;
  FakeProfileState& personal = browser.AddProfile("Personal", {"Work"});
  FakeWindowState* first = browser.AddWindow(personal);
  FakeWindowState* second = browser.AddWindow(personal);
  browser.Refresh(personal);
  browser.Answer("review", Lists({"x", "y", "z"}));
  const std::string folder = FolderOf(personal, "review");
  const std::string x = IdentityOf(first, "x"), y = IdentityOf(first, "y"), z = IdentityOf(first, "z");
  const auto answer = [&](std::initializer_list<const char*> names) {
    browser.RefreshNow(personal, folder);
    Check(browser.Answer("review", Lists(names)), "the program answers");
  };
  PinIn(personal, x, "mine");
  answer({"y", "z"});
  CheckText(Held(first, folder), "x@mine y z", "a pin moved to another folder is not closed when its address leaves the list");
  CheckText(Held(second, folder), "x@mine y z", "in any window");
  Check(personal.forgotten.empty() && KeptIn(personal, x) == "mine", "nor forgotten");

  // A page that is not a pin is the person's tab even where it still names the folder: the folder's own copy goes, and the tab stays.
  first->tabs[1].pinned = false;
  answer({"z"});
  CheckText(Held(first, folder), "x@mine -y z", "the tab stays when its address leaves the list");
  CheckText(Held(second, folder), "x@mine z", "the folder's copy goes");
  Check(personal.forgotten == std::vector<std::string>{y}, "and is kept no longer");

  // z is an ordinary tab in the first window and still a pin of the folder in the second (the windows are not in step yet): listed, it is the person's, and nothing closes.
  first->tabs[2].pinned = false;
  first->tabs[2].folder.clear();
  answer({"z"});
  CheckText(Held(first, folder), "x@mine -y -z", "the tab stays");
  CheckText(Held(second, folder), "x@mine z", "and nothing is closed for an address the person holds");
  Check(personal.forgotten.size() == 1 && KeptIn(personal, z) == folder, "or forgotten");
}

// The person moves the Live Folder to another Space (space_menu.cc MoveFolderToSpaceAt): it is made again there under a new id, its record whole (CopyFolderSubtree), its
// pins keep their identities and go with it, and the old folder goes. Gives the new id.
std::string MoveFolderTo(FakeProfileState& profile, const std::string& folder, const std::string& space) {
  const std::string to = profile.space_ids.at(space);
  const base::DictValue& registry = profile.prefs.GetDict(crescent::kWorkspaceRegistryPref);
  base::DictValue folders = profile.prefs.GetDict(crescent::kSidebarFoldersPref).Clone();
  const auto new_id = [] { return base::Uuid::GenerateRandomV4().AsLowercaseString(); };
  const auto copy = crescent::CopyFolderSubtree(folders, folder, to, "", new_id);
  CHECK(copy.has_value());
  for (const base::Value& value : copy->records) folders.FindList("folders")->Append(value.Clone());
  CHECK(crescent::DeleteSidebarFolder(folders, registry, folder).has_value());
  profile.prefs.SetDict(crescent::kSidebarFoldersPref, std::move(folders));
  for (const auto& window : profile.windows) {
    for (FakeTab& tab : window->tabs) {
      if (tab.folder != folder) continue;
      tab.folder = copy->root;
      tab.space = to;
    }
  }
  for (auto& [identity, pin] : profile.kept) {
    if (pin.folder == folder) pin.folder = copy->root;
  }
  return copy->root;
}
// The person's own copy of the item goes, pin or tab, in every window, with nothing told to the Live Folders.
void RemoveCopies(FakeProfileState& profile, const std::string& identity) {
  for (const auto& window : profile.windows) std::erase_if(window->tabs, [&identity](const FakeTab& tab) { return tab.identity == identity; });
  profile.kept.erase(identity);
}

// A Live Folder moved to another Space has a new id; its rows are kept and removed as before.
void ARowOfAMovedFolderIsKeptAndRemoved() {
  UseFile(kOne);
  FakeBrowser browser;
  FakeProfileState& personal = browser.AddProfile("Personal", {"Home", "Work"});
  FakeWindowState* first = browser.AddWindow(personal);
  FakeWindowState* second = browser.AddWindow(personal);
  browser.Refresh(personal);
  browser.Answer("review", Lists({"a", "b", "c"}));
  const std::string folder = MoveFolderTo(personal, FolderOf(personal, "review"), "Home");
  CheckText(FolderOf(personal, "review"), folder, "the moved folder is the entry's");
  CheckText(LiveRows(personal, first, folder), "a b c", "its items are live rows still");
  Check(browser.KeepAsPin(personal, first, "a"), "Keep as Pin on a row of the moved folder");
  Pass(personal);
  CheckText(Held(first, folder), "b c a", "the pin stays in the folder");
  CheckText(Held(second, folder), "b c a", "in both windows");
  CheckText(LiveRows(personal, first, folder), "b c", "and is no live row");
  const std::string b = IdentityOf(first, "b");
  Check(browser.Remove(personal, folder, b), "Remove on a row of the moved folder");
  CheckText(Held(first, folder), "c a", "the row goes");
  CheckText(Held(second, folder), "c a", "in both windows");
  browser.RefreshNow(personal, folder);
  Check(browser.Answer("review", Lists({"a", "b", "c"})), "the program lists all three still");
  CheckText(Held(first, folder), "c a", "neither the kept address nor the removed one is added again");
  CheckText(Held(second, folder), "c a", "in either window");
}

// A folder that was moved to another Space has a new id while its items keep the identities made from the old one. What the person takes out of it is theirs, and is not
// added a second time, also once they have removed their own copy.
void AnItemTakenOutOfAMovedFolderIsNotAddedAgain() {
  UseFile(kOne);
  FakeBrowser browser;
  FakeProfileState& personal = browser.AddProfile("Personal", {"Home", "Work"});
  FakeWindowState* first = browser.AddWindow(personal);
  FakeWindowState* second = browser.AddWindow(personal);
  browser.Refresh(personal);
  browser.Answer("review", Lists({"v", "x", "y", "z"}));
  const std::string made = FolderOf(personal, "review");
  const std::string v = IdentityOf(first, "v"), x = IdentityOf(first, "x"), y = IdentityOf(first, "y"), z = IdentityOf(first, "z");
  const std::string folder = MoveFolderTo(personal, made, "Home");
  Check(folder != made && FolderOf(personal, "review") == folder, "the moved folder is the entry's, under a new id");
  const auto answer = [&](std::initializer_list<const char*> names) {
    browser.RefreshNow(personal, folder);
    Check(browser.Answer("review", Lists(names)), "the program answers for the moved folder");
  };
  // x is moved to another folder; y is unpinned, and its tab closed only after an answer.
  PinIn(personal, x, "mine");
  Unpin(personal, first, "y");
  for (const char* run : {"first", "second"}) {
    answer({"v", "x", "y", "z"});
    CheckText(Held(first, folder), "v x@mine -y z", std::string("no second pin for what the person took, at the ") + run + " answer");
    CheckText(Held(second, folder), "v x@mine z", std::string("in any window, at the ") + run + " answer");
  }
  CheckText(StoredIds(*RecordIn(personal, folder)), v + " " + x + " " + y + " " + z, "the items stay stored under the identities they have");
  Check(crescent::LiveClosedOf(*RecordIn(personal, folder)) == std::vector<std::string>{y, x}, "and what the person took is closed");
  CloseTab(first, "y");
  RemoveCopies(personal, x);
  // v is unpinned and its tab closed before any answer.
  Unpin(personal, first, "v");
  CloseTab(first, "v");
  for (const char* run : {"third", "fourth"}) {
    answer({"v", "x", "y", "z"});
    CheckText(Held(first, folder), "z", std::string("nor after the person removed their copies, at the ") + run + " answer");
    CheckText(Held(second, folder), "z", std::string("in any window, at the ") + run + " answer");
  }
  FakeWindowState* later = browser.AddWindow(personal);
  browser.Fill(personal, later);
  CheckText(Pins(later), "z", "a window opened later is not given them");
  // What the program stops listing is forgotten, and is a new item when it lists it again.
  answer({"z"});
  Check(RecordIn(personal, folder)->Find(crescent::kLiveClosedKey) == nullptr, "what left the list is no longer closed");
  answer({"v", "x", "y", "z"});
  CheckText(Held(first, folder), "z v x y", "listed again after that, they are new items");
}

// A pin the person moves out of the folder and puts back is theirs: it is not retitled, and not closed when its address leaves the list.
void AnItemPutBackStaysThePersons() {
  UseFile(kOne);
  FakeBrowser browser;
  FakeProfileState& personal = browser.AddProfile("Personal", {"Work"});
  FakeWindowState* first = browser.AddWindow(personal);
  browser.Refresh(personal);
  browser.Answer("review", Lists({"x", "y"}));
  const std::string folder = FolderOf(personal, "review");
  const std::string x = IdentityOf(first, "x");
  PinIn(personal, x, "mine");
  browser.RefreshNow(personal, folder);
  Check(browser.Answer("review", Lists({"x", "y"})), "the program answers while the pin is elsewhere");
  PinIn(personal, x, folder);
  browser.RefreshNow(personal, folder);
  Check(browser.Answer("review", Exited(0, R"([{"title":"X again","url":"https://example.com/x"},{"title":"y","url":"https://example.com/y"}])")), "it answers with another title");
  CheckText(first->tabs[0].title, "x", "the pin that was put back keeps its title");
  Check(!personal.retitled_pins.contains(x), "and so does the Profile's record of it");
  browser.RefreshNow(personal, folder);
  Check(browser.Answer("review", Lists({"y"})), "it lists x no longer");
  CheckText(Held(first, folder), "x y", "the pin that was put back stays");
  Check(std::ranges::count(crescent::LiveRowsOfFolder(personal.prefs.GetDict(crescent::kSidebarFoldersPref), folder), x) == 0, "it is the person's pin, not a live row");
  Check(personal.forgotten.empty(), "and is not forgotten");
}

// A pin removed on a phone reaches the Live Folders as an unpin does (phone_sync_apply.cc RemovePin): the pin goes in every window and is not given back.
void AnItemRemovedOnAPhoneStaysRemoved() {
  UseFile(kOne);
  FakeBrowser browser;
  FakeProfileState& personal = browser.AddProfile("Personal", {"Work"});
  FakeWindowState* first = browser.AddWindow(personal);
  browser.Refresh(personal);
  browser.Answer("review", Lists({"a", "b"}));
  const std::string a = IdentityOf(first, "a");
  CloseTab(first, "a");
  personal.kept.erase(a);
  crescent::NoteLiveItemRemoved(&personal.prefs, a);
  FakeWindowState* later = browser.AddWindow(personal);
  browser.Fill(personal, later);
  CheckText(Pins(later), "b", "a new window is not given it");
  browser.RefreshNow(personal, FolderOf(personal, "review"));
  browser.Answer("review", Lists({"a", "b"}));
  CheckText(Pins(first), "b", "nor is an open one while the program lists it");
}

void APlaceChosenAgainRunsAtOnce() {
  UseFile(kOne);
  FakeBrowser browser;
  FakeProfileState& personal = browser.AddProfile("Personal", {"Work"});
  browser.AddWindow(personal);
  browser.Refresh(personal);
  browser.Answer("review", Lists({"a"}));
  const auto waits = [&](bool inert) {
    config::LiveFoldersResolved file = Entries(kOne);
    file.entries[0].inert = inert;
    file.entries[0].status = inert ? "choose a folder for `finance` on this computer" : "";
    crescent::LiveFolderFileEntries::Get().SetResolvedForTesting(file);
    browser.Minute();
    browser.Refresh(personal);
  };
  waits(true);
  browser.Minutes(3);
  Check(browser.started == 1, "an entry that waits for a place runs nothing");
  waits(false);
  Check(browser.started == 2, "with the place chosen again it runs at once, not after `every`");
}

// A program that waits in the runner while its entry changes does not start, and the new one is asked for at once.
void AChangeCancelsTheProgramThatWaits() {
  UseFile(kTwo);
  FakeBrowser browser;
  FakeProfileState& personal = browser.AddProfile("Personal", {"Home", "Work"});
  browser.AddWindow(personal);
  browser.Refresh(personal);
  Check(browser.runs.size() == 2 && browser.Waiting("reading") == 1, "two programs are asked for");
  const uint64_t old = browser.last_run;
  config::LiveFoldersResolved file = Entries(kTwo);
  file.entries[1].argv = {"scripts/moved"};
  crescent::LiveFolderFileEntries::Get().SetResolvedForTesting(file);
  browser.Refresh(personal);
  Check(browser.unless_started == std::vector<uint64_t>{old} && browser.cancelled.empty(), "the old one is cancelled if it still waits, the other goes on");
  browser.Refresh(personal);
  Check(browser.unless_started.size() == 1 && browser.started == 2, "once");
  browser.Answer("reading", Cancelled());
  Check(browser.started == 3 && browser.Waiting("reading") == 1 && browser.runs.back().argv == std::vector<std::string>{"scripts/moved"}, "and the new one is asked for at once");
  browser.Answer("review", Cancelled());
  Check(browser.started == 3, "a run that was cancelled without a change is not asked for again at once");
}

// More folders due than the runner holds: the refused ones have not failed, and are asked for again at the next tick.
void AFullQueueIsNoFailure() {
  std::string file;
  for (int i = 0; i < 40; ++i) {
    const std::string id = "e" + std::to_string(i);
    file += "[live." + id + "]\nname = \"" + id + "\"\nspace = \"Work\"\nrun = [\"scripts/" + id + "\"]\n";
  }
  UseFile(file);
  FakeBrowser browser;
  FakeProfileState& personal = browser.AddProfile("Personal", {"Work"});
  FakeProfileState& office = browser.AddProfile("Office", {"Work"});
  browser.AddWindow(personal);
  browser.AddWindow(office);
  browser.Refresh(personal);
  browser.Refresh(office);
  Check(browser.runs.size() == 65 && browser.refused.size() == 15, "80 are due: one runs, 64 wait, 15 are refused");
  std::vector<std::string> refused;
  for (const FakeRun& run : browser.refused) refused.push_back(FolderOf(office, run.id));
  browser.AnswerRefused();
  for (const std::string& folder : refused) {
    const crescent::LiveRunState* state = crescent::FindLiveRunState(folder);
    Check(state && state->schedule.failures == 0 && !state->schedule.running && state->ran.is_null() && state->failure.empty(), "a refused run is no failure");
    Check(!browser.Notice(office, folder).mark, "and leaves no mark");
  }
  for (int i = 0; i < 20; ++i) browser.Answer("e" + std::to_string(i), Lists({"a"}));
  int before = browser.started;
  browser.Minute();
  Check(browser.started == before + 15 && browser.refused.empty(), "the refused ones are asked for at the next tick");

  // Refresh Now on a folder that is not due, refused: it is asked for again at the next tick too.
  const std::string done = FolderOf(personal, "e0");
  for (int i = 0; browser.runs.size() < 65; ++i) browser.RefreshNow(personal, FolderOf(personal, "e" + std::to_string(i + 1)));
  browser.RefreshNow(personal, done);
  Check(browser.refused.size() == 1, "with the queue full, Refresh Now is refused");
  browser.AnswerRefused();
  before = browser.started;
  browser.Minute();
  Check(browser.started == before + 1, "and the folder is asked for again at the next tick");
}

void TheMenuOffersAnEntryWhereItsFolderGoes() {
  const config::LiveFoldersResolved file = Entries("[live.a]\nname = \"A\"\nspace = \"Work\"\nrun = [\"scripts/a\"]\n");
  World world = MakeWorld({"Home"});
  AddSpace(world, "Work", /*draft=*/true);
  const std::string draft = world.space_ids.at("Work");
  AddSpace(world, "Work");
  const std::string first = world.space_ids.at("Work");
  AddSpace(world, "work");
  const std::string second = world.space_ids.at("work");
  const auto offered = [&](const std::string& space) { return crescent::OffersLiveEntry(file.entries[0], "Personal", world.registry, world.folders, space); };
  Check(offered(first) && !offered(second) && !offered(draft) && !offered(world.space_ids.at("Home")) && !offered(""), "only the first real Space of the name offers the entry");
  config::LiveFolderEntry other = file.entries[0];
  other.profile = "Someone else";
  Check(!crescent::OffersLiveEntry(other, "Personal", world.registry, world.folders, first), "not an entry of another Profile");
  other = file.entries[0];
  other.inert = true;
  Check(!crescent::OffersLiveEntry(other, "Personal", world.registry, world.folders, first), "nor one that waits for a place");
  crescent::EnsureLiveScriptFolders(file.entries, "Personal", base::ListValue(), world.registry, world.folders, nullptr);
  const base::DictValue* made = RecordOf(world, "a");
  Check(made && *made->FindString("space_id") == first, "and that is the Space the folder is made in");
  Check(!offered(first), "an entry that has its folder is offered nowhere");
}

// Delete Space with Move (space_operations.h). What MoveSpaceFoldersInto makes is plain for both kinds of Live Folder: it is what stands beside the old folders while the tabs
// move, and what stays when a move stops half way, so no two folders are ever filled by one program or feed. Once every tab has moved, KeepMovedFeeds gives a feed folder's
// new one its feed back; a program's stays plain.
void AMovedSpacesFeedStaysAFeedOnlyWhenEveryTabMoved() {
  World world = MakeWorld({"Home", "Work"});
  crescent::EnsureLiveScriptFolders(Entries(kTwo).entries, "Personal", base::ListValue(), world.registry, world.folders, nullptr);
  const std::string script = crescent::FolderOfLiveScript(world.folders, "review");
  const std::string stays = crescent::FolderOfLiveScript(world.folders, "reading");  // in Home
  crescent::ApplyLiveItems(world.folders, script, {Item("https://example.com/a", "A")}, {}, base::Time::Now(), &IdentityFor);
  crescent::CloseLiveItem(world.folders, "pin:https://example.com/a");
  const std::optional<std::string> feed = crescent::CreateSidebarFolder(world.folders, world.registry, world.space_ids.at("Work"), u"News");
  CHECK(feed.has_value());
  for (base::Value& value : *world.folders.FindList("folders")) {
    base::DictValue& record = value.GetDict();
    if (*record.FindString("id") == *feed) record.Set(crescent::kLiveFeedKey, "https://example.com/feed.xml");
  }
  crescent::ApplyLiveItems(world.folders, *feed, {Item("https://example.com/n", "N"), Item("https://example.com/o", "O")}, {}, base::Time::Now(), &IdentityFor);
  crescent::CloseLiveItem(world.folders, "pin:https://example.com/o");
  const base::DictValue before = world.folders.Clone();
  base::DictValue registry = world.registry.Clone();
  base::DictValue folders = world.folders.Clone();
  const auto renamed = crescent::MoveSpaceFoldersInto(registry, folders, world.space_ids.at("Work"), world.space_ids.at("Home"));
  Check(renamed && renamed->size() == 2, "both folders move");
  if (!renamed || renamed->size() != 2) return;
  const auto plain = [](const base::DictValue* record) {
    return record && !record->Find(kLiveScriptKey) && !record->Find(crescent::kLiveFeedKey) && !record->Find(kLiveItemsKey) && !record->Find(crescent::kLiveClosedKey) &&
           !record->Find(kLiveUpdatedKey);
  };
  // A move that stops half way: the old folders stay as they were beside these.
  for (const auto& [old_id, new_id] : *renamed) {
    const base::DictValue* record = crescent::FindSidebarFolder(folders, new_id);
    Check(plain(record), "while the old folder may stay, the folder that arrives is a plain folder");
    Check(record && *record->FindString("name") == *crescent::FindSidebarFolder(before, old_id)->FindString("name"), "with its name");
  }
  // Every tab moved: the old folders go.
  crescent::KeepMovedFeeds(before, *renamed, folders);
  Check(plain(crescent::FindSidebarFolder(folders, renamed->at(script))), "a program's folder arrives plain");
  const base::DictValue* moved = crescent::FindSidebarFolder(folders, renamed->at(*feed));
  const base::DictValue* old = crescent::FindSidebarFolder(before, *feed);
  CHECK(moved && old);
  for (const char* key : {crescent::kLiveFeedKey, kLiveItemsKey, crescent::kLiveClosedKey, kLiveUpdatedKey}) {
    Check(old->Find(key) && moved->Find(key) && *moved->Find(key) == *old->Find(key), std::string("a feed folder that arrives keeps its ") + key);
  }
  Check(!moved->Find(kLiveScriptKey) && *moved->FindString("space_id") == world.space_ids.at("Home"), "as a feed of the other Space");
  Check(crescent::IsValidSidebarFolders(folders, registry), "and the folders are ones the browser accepts");
  Check(*crescent::FindSidebarFolder(folders, stays) == *crescent::FindSidebarFolder(before, stays), "a Live Folder of the Space that stays is untouched");
}

// ---- With the config service: the file is followed, and config-status.json says what the folders came to ----

template <typename Condition>
bool WaitUntil(Condition condition) {
  const base::TimeTicks deadline = base::TimeTicks::Now() + base::Seconds(20);
  while (!condition()) {
    if (base::TimeTicks::Now() > deadline) return false;
    base::RunLoop loop;
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, loop.QuitClosure(), base::Milliseconds(20));
    loop.Run();
  }
  return true;
}

// The item of the list `key` of config-status.json whose `id` is `id` and, when `kind` is given, whose `kind` is it.
std::optional<base::DictValue> StatusItem(const base::FilePath& path, const char* key, const std::string& id, const std::string& kind = std::string()) {
  std::string text;
  if (!base::ReadFileToString(path, &text)) return std::nullopt;
  const std::optional<base::DictValue> document = base::JSONReader::ReadDict(text, 0);
  const base::ListValue* list = document ? document->FindList(key) : nullptr;
  if (!list) return std::nullopt;
  for (const base::Value& value : *list) {
    const base::DictValue* item = value.GetIfDict();
    const std::string* found = item ? item->FindString("id") : nullptr;
    if (!found || *found != id) continue;
    if (!kind.empty() && (!item->FindString("kind") || *item->FindString("kind") != kind)) continue;
    return item->Clone();
  }
  return std::nullopt;
}
std::string StatusText(const std::optional<base::DictValue>& item, const char* key) {
  const std::string* text = item ? item->FindString(key) : nullptr;
  return text ? *text : std::string();
}

void TheServiceAndTheStatusFile() {
  crescent::ResetLiveRunStatesForTesting();
  crescent::LiveFolderFileEntries& entries = crescent::LiveFolderFileEntries::Get();
  entries.ResetForTesting();
  base::ScopedTempDir dir;
  CHECK(dir.CreateUniqueTempDir());
  crescent::ConfigServiceOptions options;
  options.config_folder = dir.GetPath().AppendASCII("config");
  options.defaults_folder = dir.GetPath().AppendASCII("defaults");
  options.status_file = dir.GetPath().AppendASCII("user-data").AppendASCII("config-status.json");
  options.debounce = base::Milliseconds(40);
  const base::FilePath file = options.config_folder.AppendASCII(config::kLiveFoldersFileName);
  const base::FilePath status = options.status_file;
  CHECK(base::CreateDirectory(options.config_folder));
  CHECK(base::WriteFile(file, kOne));
  int told = 0;
  const base::CallbackListSubscription subscription = entries.Subscribe(base::BindRepeating([](int* count) { ++*count; }, base::Unretained(&told)));
  {
    crescent::ConfigService service(options);
    entries.Attach(&service);
    service.Start();
    Check(WaitUntil([&] { return entries.Find("review") != nullptr; }), "the entries arrive from the file");
    Check(told == 1, "and the windows are told");
    CheckText(entries.DeclaringFile(entries.Find("review") ? entries.Find("review")->file : std::string()).AsUTF8Unsafe(), file.AsUTF8Unsafe(), "the runner is told which file declares them");
    // Programs of another kind stay when the Live Folders' are declared.
    config::ProgramEntry command;
    command.kind = "command";
    command.id = "user.standup";
    command.file = "commands.jsonc";
    command.program = "scripts/standup";
    service.SetDeclaredProgramsOfKind("command", {command});
    entries.DeclarePrograms();
    // The service writes on its own sequence, in the order it is told: the entry's program was declared before the command was, so the file is waited for until it has
    // the command, the last thing told.
    Check(WaitUntil([&] { return StatusItem(status, "programs", "user.standup", "command").has_value(); }), "config-status.json lists the command");
    Check(StatusItem(status, "programs", "review", "live_folder").has_value(), "and the entry's program");
    CheckText(StatusText(StatusItem(status, "programs", "review", "live_folder"), "skipped"), crescent::ScriptRunner::Get().StartRefusal(),
              "with why it does not run while the switch is off");
    Check(!crescent::ScriptRunner::Get().StartRefusal().empty(), "(the switch is off here)");

    // What the engine says of the folders.
    FakeBrowser browser;
    browser.config_folder = options.config_folder;
    FakeProfileState& personal = browser.AddProfile("Personal", {"Work"});
    FakeWindowState* window = browser.AddWindow(personal);
    browser.Refresh(personal);
    browser.Answer("review", Lists({"a", "b"}));
    Check(WaitUntil([&] { return StatusItem(status, "liveFolders", "review") && StatusItem(status, "liveFolders", "review")->FindInt("items") == 2; }),
          "liveFolders tells what the folder holds");
    CheckText(StatusText(StatusItem(status, "liveFolders", "review"), "problem"), "", "with no problem");
    const std::string review = FolderOf(personal, "review");
    // Keep as Pin and Remove are told at once, with no run of the program.
    Check(browser.KeepAsPin(personal, window, "a"), "(a row is kept)");
    Check(WaitUntil([&] { return StatusItem(status, "liveFolders", "review") && StatusItem(status, "liveFolders", "review")->FindInt("items") == 1; }),
          "after Keep as Pin the folder holds one item fewer");
    Check(browser.Remove(personal, review, IdentityOf(window, "b")), "(a row is removed)");
    Check(WaitUntil([&] { return StatusItem(status, "liveFolders", "review") && StatusItem(status, "liveFolders", "review")->FindInt("items") == 0; }),
          "and after Remove it holds none");
    base::DictValue folders = personal.prefs.GetDict(crescent::kSidebarFoldersPref).Clone();
    crescent::DeleteSidebarFolder(folders, personal.prefs.GetDict(crescent::kWorkspaceRegistryPref), review);
    personal.prefs.SetDict(crescent::kSidebarFoldersPref, std::move(folders));
    crescent::DismissLiveScripts(&personal.prefs, {"review"});
    browser.Refresh(personal);
    Check(WaitUntil([&] { return StatusText(StatusItem(status, "liveFolders", "review"), "problem") == config::kLiveDismissedReason; }),
          "a dismissed entry is listed, and says how to bring it back");

    // An edit of the file reaches the windows.
    CHECK(base::WriteFile(file, kTwo));
    Check(WaitUntil([&] { return entries.Find("reading") != nullptr && told == 2; }), "a changed file is followed, and the windows told once more");
    Check(WaitUntil([&] { return StatusItem(status, "programs", "reading", "live_folder").has_value(); }), "the new entry's program is listed");
    Check(StatusItem(status, "programs", "user.standup", "command").has_value(), "and the programs of another kind are kept");

    // local/live-folders.toml: a table of its own is one more entry, and one with a shared id takes its place. Each program is declared by the file that holds it.
    const base::FilePath local = options.config_folder.AppendASCII("local").AppendASCII("live-folders.toml");
    CHECK(base::CreateDirectory(local.DirName()));
    CHECK(base::WriteFile(local, "[live.review]\nname = \"Review\"\nspace = \"Work\"\nrun = [\"scripts/here\"]\n[live.mine]\nname = \"Mine\"\nspace = \"Work\"\nrun = [\"scripts/mine\"]\n"));
    Check(WaitUntil([&] { return entries.Find("mine") != nullptr && told == 3; }), "an entry that only local/live-folders.toml has is used, and the windows told once more");
    Check(entries.Find("review") && entries.Find("review")->argv == std::vector<std::string>{"scripts/here"} && entries.Find("reading"), "one with a shared id takes its place, and the other stays");
    Check(WaitUntil([&] { return StatusText(StatusItem(status, "programs", "mine", "live_folder"), "file") == "local/live-folders.toml"; }), "its program is listed with the file that declares it");
    CheckText(StatusText(StatusItem(status, "programs", "review", "live_folder"), "file"), "local/live-folders.toml", "and so is the one that takes a shared one's place");
    CheckText(StatusText(StatusItem(status, "programs", "reading", "live_folder"), "file"), "live-folders.toml", "and the shared one with the shared file");
    crescent::ResetLiveRunStatesForTesting();
    FakeBrowser other;
    other.config_folder = options.config_folder;
    FakeProfileState& second = other.AddProfile("Personal", {"Work", "Home"});
    other.AddWindow(second);
    other.Refresh(second);
    const auto declared = [&other](const std::string& id) {
      for (const FakeRun& run : other.runs) {
        if (run.id == id) return run.declared_in.AsUTF8Unsafe();
      }
      return std::string("no run");
    };
    CheckText(declared("mine"), local.AsUTF8Unsafe(), "a run is held to the local file");
    CheckText(declared("reading"), file.AsUTF8Unsafe(), "and a shared one's to the shared file");
    CHECK(base::DeleteFile(local));
    Check(WaitUntil([&] { return !entries.Find("mine") && entries.Find("review") && entries.Find("review")->argv == std::vector<std::string>{"scripts/prs"}; }), "without the file the shared entries are back");
    Check(entries.Find("review") && entries.Find("review")->file == "live-folders.toml", "declared by the shared file");

    // A program that is named by a place of local/paths.toml waits for that place, and says so. It is started from there, and again when the place is another one.
    crescent::ResetLiveRunStatesForTesting();
    FakeBrowser placed;
    placed.config_folder = options.config_folder;
    FakeProfileState& third = placed.AddProfile("Personal", {"Work"});
    placed.AddWindow(third);
    placed.Refresh(third);
    placed.Answer("review", Lists({"a"}));
    const std::string folder = FolderOf(third, "review");
    CHECK(base::WriteFile(file, "[live.review]\nname = \"Review\"\nspace = \"Work\"\nrun = [\"{path:tools}/prs\", \"-v\"]\n"));
    Check(WaitUntil([&] { return entries.Find("review") && entries.Find("review")->inert; }), "a place this computer does not have is waited for");
    const std::string choose = "choose a folder for `tools` on this computer";
    Check(WaitUntil([&] { return StatusText(StatusItem(status, "programs", "review", "live_folder"), "skipped") == choose; }), "the status says for which");
    placed.Refresh(third);
    Check(placed.runs.empty(), "nothing runs");
    Check(placed.Notice(third, folder).tooltip == base::UTF8ToUTF16("Not updating: " + choose), "and the folder says why");
    const base::FilePath paths = options.config_folder.AppendASCII("local").AppendASCII("paths.toml");
    CHECK(base::WriteFile(paths, "[paths]\ntools = \"/opt/tools\"\n"));
    Check(WaitUntil([&] { return entries.Find("review") && entries.Find("review")->place == "/opt/tools/prs"; }), "the place is taken from local/paths.toml, with no change of live-folders.toml");
    placed.Refresh(third);
    Check(placed.runs.size() == 1 && placed.runs[0].argv == std::vector<std::string>({"/opt/tools/prs", "-v"}), "and the program is started from there at once");
    Check(placed.Notice(third, folder).tooltip.empty(), "with nothing more to say");
    placed.Answer("review", Lists({"a"}));
    CHECK(base::WriteFile(paths, "[paths]\ntools = \"/opt/other\"\n"));
    Check(WaitUntil([&] { return entries.Find("review") && entries.Find("review")->place == "/opt/other/prs"; }), "a place that moved is followed");
    placed.Refresh(third);
    Check(placed.runs.size() == 1 && placed.runs[0].argv.front() == "/opt/other/prs", "and its program runs at once");
    entries.Detach(&service);
  }
  entries.ResetForTesting();
}

}  // namespace

int main(int argc, char** argv) {
  base::AtExitManager exit_manager;
  CHECK(base::i18n::InitializeICU());  // GURL's host tables, and the time formats
  base::CommandLine::Init(argc, argv);
  // Never the person's own Omarchy folder (config_service.h).
  base::CommandLine::ForCurrentProcess()->AppendSwitchASCII(crescent::kOmarchyStateDirSwitch, "/nonexistent/omarchy");
  TestTimeouts::Initialize();
  base::test::TaskEnvironment task_environment;
  EntriesMakeTheirFolders();
  ASpaceIsMatchedByNameAndMustBeReal();
  AnEntryThatWaitsMakesNothing();
  ADeletedFolderIsNotMadeAgain();
  TheDismissedListIsShortAndOnlyAScriptFolderNamesAnEntry();
  ItemsAreShownAsTheBrowserShowsThem();
  AnAnswerAddsAndRemovesItems();
  TheWordsOfAFailure();
  TheRetryTimesAndOneRunAtATime();
  TheMarkRule();
  ATimeIsWrittenForAPerson();
  OneRunServesEveryWindow();
  AFailureKeepsTheItemsAndMarksEveryWindow();
  TheRetryTimesAreCountedFromTheRunsStart();
  AnItemThePersonClosedStaysClosed();
  TheLiveRowsAreTheItemsNotClosedInTheProgramsOrder();
  KeepAsPinMakesTheRowThePersonsOwnPin();
  KeepAsPinLeavesNoOldCopy();
  RemoveClosesTheRowAndKeepsItAway();
  RemoveMakesRoomOnlyForWhatItCloses();
  ADeletedFolderIsNotMadeAgainByTheEngine();
  AWindowClosingWhileAnotherStays();
  TheLastWindowClosingCancelsTheRuns();
  APrivateWindowRunsNothing();
  TheFirstLookRunsWhatWasDueBeforeIt();
  TheFirstLookMakesNothingElseDue();
  TheFirstLookWaitsForTheFile();
  TheSwitchTurningOnRunsWhatWaited();
  AnEntryThatChangesIsRunAtOnce();
  TheFullPassMakesAFolderWhoseSpaceCame();
  AFeedFolder();
  AnItemListedAgainLeavesThePersonsTab();
  APinMadeAgainOutsideTheFolderIsThePersons();
  APinMovedOutOfTheFolderStays();
  AnItemTakenOutOfAMovedFolderIsNotAddedAgain();
  ARowOfAMovedFolderIsKeptAndRemoved();
  AnItemPutBackStaysThePersons();
  AnItemRemovedOnAPhoneStaysRemoved();
  APlaceChosenAgainRunsAtOnce();
  AChangeCancelsTheProgramThatWaits();
  AFullQueueIsNoFailure();
  TheMenuOffersAnEntryWhereItsFolderGoes();
  AMovedSpacesFeedStaysAFeedOnlyWhenEveryTabMoved();
  TheServiceAndTheStatusFile();
  printf("live script: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
