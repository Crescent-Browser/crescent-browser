// Copyright 2026 Crescent Authors. MIT License.
// The commit that says whether the preferences reached the file (crescent/prefs_on_disk.h). A write is made to fail by a folder standing where the file belongs.
#include <algorithm>
#include <cstdio>
#include <functional>
#include <iostream>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/at_exit.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "base/run_loop.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/to_string.h"
#include "base/task/single_thread_task_executor.h"
#include "base/task/single_thread_task_runner.h"
#include "base/task/thread_pool/thread_pool_instance.h"
#include "base/threading/platform_thread.h"
#include "base/time/time.h"
#include "base/values.h"
#include "components/prefs/json_pref_store.h"
#include "components/prefs/pref_registry_simple.h"
#include "components/prefs/pref_service.h"
#include "components/prefs/pref_service_factory.h"
#include "crescent/browser_import.h"
#include "crescent/import_persistence.h"
#include "components/prefs/in_memory_pref_store.h"
#include "crescent/prefs_on_disk.h"
#include "crescent/removal_ledger.h"
#include "crescent/removal_prefs.h"
#include "crescent/workspace_registry.h"
#include "crescent/folder_registry.h"

namespace {

int g_checks = 0;
int g_failures = 0;

void Check(bool condition, const char* name) {
  ++g_checks;
  if (condition) return;
  ++g_failures;
  std::cerr << "FAIL: " << name << "\n";
}

constexpr char kPins[] = "crescent.kept_pins";
constexpr char kRemoved[] = "crescent.removed_pins";
constexpr char kSpaces[] = "crescent.workspaces";
constexpr char kName[] = "profile.name";
constexpr char kUnset[] = "crescent.sidebar_folders";

base::ListValue Pins(const std::vector<std::string>& ids) {
  base::ListValue list;
  for (const std::string& id : ids) list.Append(base::DictValue().Set("id", id).Set("url", "https://example.org/" + id));
  return list;
}

std::set<base::FilePath> Missing(const std::vector<crescent::StoredPrefs>& stores, base::TimeDelta patience = crescent::kCommitPatience, const std::function<void()>& meanwhile = {}) {
  std::optional<std::set<base::FilePath>> answer;
  base::RunLoop loop;
  crescent::CommitAndCheckOnDisk(stores, {kPins, kRemoved}, base::BindOnce(
      [](std::optional<std::set<base::FilePath>>* answer, base::OnceClosure quit, std::set<base::FilePath> missing) {
        Check(!answer->has_value(), "answered once");
        *answer = std::move(missing);
        std::move(quit).Run();
      }, &answer, loop.QuitClosure()), patience);
  if (meanwhile) meanwhile();
  loop.Run();
  return *answer;
}
bool Commit(PrefService* prefs, const base::FilePath& file) { return Missing({{prefs, file}}).empty(); }

// Whether the file, looked at after a commit, has the pin. `meanwhile` runs between the commit and the look.
std::optional<bool> Holds(PrefService* prefs, const base::FilePath& file, const std::string& pin, const std::function<void()>& meanwhile = {}, base::TimeDelta patience = crescent::kCommitPatience) {
  std::optional<std::optional<bool>> answer;
  base::RunLoop loop;
  crescent::CommitAndLook(prefs, file, {kPins}, base::BindOnce([](std::string pin, const base::DictValue& preferences) {
        const base::ListValue* pins = preferences.FindListByDottedPath(kPins);
        return pins && std::ranges::any_of(*pins, [&](const base::Value& one) { return one.is_dict() && *one.GetDict().FindString("id") == pin; });
      }, pin), base::BindOnce([](std::optional<std::optional<bool>>* answer, base::OnceClosure quit, std::optional<bool> held) {
        Check(!answer->has_value(), "a look answers once");
        *answer = held;
        std::move(quit).Run();
      }, &answer, loop.QuitClosure()), patience);
  if (meanwhile) meanwhile();
  loop.Run();
  return *answer;
}

}  // namespace


// (A deletion's markers made by hand, for the checks below: the production writers are the lists' own, SetImportedLibrary and the kept pins.)
void MarkDeleted(PrefService* prefs, const char* type, const std::set<std::string>& things) {
  std::vector<crescent::removals::Marker> added;
  for (const std::string& thing : things) added.push_back(crescent::NewMarker(type, thing));
  crescent::AddMarkers(prefs, added);
  prefs->CommitPendingWrite();
}

// Every delete writes a marker for every single thing it removes, not only for the container (docs/plans/removals-without-questions.md, 7.1), and any other reason writes none.
base::DictValue Records(const char* list, const std::vector<std::pair<std::string, std::string>>& ids_and_spaces) {
  base::ListValue records;
  for (const auto& [id, space] : ids_and_spaces) {
    base::DictValue record = base::DictValue().Set("id", id).Set("name", id);
    if (!space.empty()) {
      record.Set("space_id", space);
      record.Set("parent_id", "");
    }
    records.Append(std::move(record));
  }
  return base::DictValue().Set("version", 1).Set(list, std::move(records));
}
std::set<std::string> Things(PrefService* prefs, const char* type) {
  std::set<std::string> out;
  for (const crescent::removals::Marker& marker : crescent::ReadRemovalMarkers(prefs))
    if (marker.type == type) out.insert(marker.thing);
  return out;
}
void EveryThingGetsItsOwnMarker() {
  using crescent::removals::Why;
  auto registry = base::MakeRefCounted<PrefRegistrySimple>();
  registry->RegisterDictionaryPref(crescent::kWorkspaceRegistryPref);
  registry->RegisterDictionaryPref(crescent::kSidebarFoldersPref);
  registry->RegisterListPref(crescent::kRemovalMarkersPref);
  registry->RegisterDictionaryPref(crescent::kImportedLibraryPref);
  PrefServiceFactory factory;
  factory.set_user_prefs(base::MakeRefCounted<InMemoryPrefStore>());
  std::unique_ptr<PrefService> prefs = factory.Create(registry);
  const auto spaces = [](const std::vector<std::string>& ids) {
    base::ListValue list;
    for (const std::string& id : ids) list.Append(base::DictValue().Set("id", id).Set("name", id));
    return base::DictValue().Set("version", 1).Set("spaces", std::move(list));
  };
  prefs->SetDict(crescent::kWorkspaceRegistryPref, spaces({"s1", "s2", "s3"}));
  prefs->SetDict(crescent::kSidebarFoldersPref, Records("folders", {{"f1", "s2"}, {"f2", "s2"}, {"f3", "s2"}, {"g1", "s1"}}));

  // Delete Space: the Space and each of its folders (at every depth) have a marker; what stays has none.
  crescent::SetSidebarFolders(prefs.get(), Records("folders", {{"g1", "s1"}}), Why::kPersonDeleted);
  crescent::SetSpaceRegistry(prefs.get(), spaces({"s1", "s3"}), Why::kPersonDeleted);
  Check(Things(prefs.get(), "space") == std::set<std::string>({"s2"}), "Delete Space: a marker for the Space");
  Check(Things(prefs.get(), "folder") == std::set<std::string>({"f1", "f2", "f3"}), "Delete Space: a marker for each of its folders, none for the one that stays");

  // Delete Folder: the folder and each folder inside it.
  prefs->ClearPref(crescent::kRemovalMarkersPref);
  prefs->SetDict(crescent::kSidebarFoldersPref, Records("folders", {{"f1", "s1"}, {"f2", "s1"}, {"f3", "s1"}}));
  crescent::SetSidebarFolders(prefs.get(), Records("folders", {{"f1", "s1"}}), Why::kPersonDeleted);
  Check(Things(prefs.get(), "folder") == std::set<std::string>({"f2", "f3"}) && Things(prefs.get(), "space").empty(), "Delete Folder: a marker for the folder and each one inside it");

  // The same drops for any other reason write none (the apply round, a move taken back, linking, an import, a draft).
  for (const Why why : {Why::kApplied, Why::kMoveTakenBack, Why::kLinking, Why::kImported, Why::kDraft, Why::kRepaired}) {
    prefs->ClearPref(crescent::kRemovalMarkersPref);
    prefs->SetDict(crescent::kSidebarFoldersPref, Records("folders", {{"f1", "s1"}, {"f2", "s1"}}));
    prefs->SetDict(crescent::kWorkspaceRegistryPref, spaces({"s1", "s3"}));
    crescent::SetSidebarFolders(prefs.get(), Records("folders", {}), why);
    crescent::SetSpaceRegistry(prefs.get(), spaces({"s1"}), why);
    Check(crescent::ReadRemovalMarkers(prefs.get()).empty(), (std::string("no marker for ") + crescent::removals::WhyName(why)).c_str());
  }
  // A draft Space that goes is never marked, even as the person's.
  base::ListValue draft_list;
  draft_list.Append(base::DictValue().Set("id", "d1").Set("name", "d").Set("draft", true));
  prefs->SetDict(crescent::kWorkspaceRegistryPref, base::DictValue().Set("version", 1).Set("spaces", std::move(draft_list)));
  crescent::SetSpaceRegistry(prefs.get(), spaces({"s1"}), Why::kPersonDeleted);
  Check(crescent::ReadRemovalMarkers(prefs.get()).empty(), "a draft is no deletion");

  // Imported pages never opened: a marker each.
  MarkDeleted(prefs.get(), "pin", {"i1", "i2"});
  Check(Things(prefs.get(), "pin") == std::set<std::string>({"i1", "i2"}), "imported pages not opened yet have a marker each");

  // Review 3 (point 7): while it is not known whether this computer syncs, markers are written; once it is known that it does not, the ones written early are cleared and none are written; a role that
  // starts (sync in use) takes that back for good; and a Profile no Hub reads never keeps more than kMaxMarkers.
  {
    crescent::RemovalLedger::SetLoadedPrefsSource(base::BindRepeating([](PrefService* prefs) { return std::vector<PrefService*>{prefs}; }, prefs.get()));
    prefs->ClearPref(crescent::kRemovalMarkersPref);
    crescent::AddMarkers(prefs.get(), {crescent::NewMarker("pin", "early")});
    Check(crescent::MarkersAreWanted() && crescent::ReadRemovalMarkers(prefs.get()).size() == 1, "not known yet whether this computer syncs: the marker is written");
    int told = 0;
    bool wanted_then = true;
    crescent::WhenSyncIsKnown(base::BindOnce([](int* told, bool* wanted) { ++*told; *wanted = crescent::MarkersAreWanted(); }, &told, &wanted_then));
    Check(told == 0, "who asks before the disk was looked at waits");
    crescent::NoteThisComputerDoesNotSync();
    Check(told == 1 && !wanted_then, "and is told once, with the answer");
    crescent::WhenSyncIsKnown(base::BindOnce([](int* told) { ++*told; }, &told));
    Check(told == 2, "from then on at once");
    Check(!crescent::MarkersAreWanted() && crescent::ReadRemovalMarkers(prefs.get()).empty(), "known that it does not: what was written early is cleared");
    for (int i = 0; i < 20; ++i) crescent::AddMarkers(prefs.get(), {crescent::NewMarker("pin", "p" + std::to_string(i))});
    Check(crescent::ReadRemovalMarkers(prefs.get()).empty(), "and 20 deletions write none (a person who never set up sync ends up with no marker)");
    crescent::NoteSyncInUse();
    crescent::AddMarkers(prefs.get(), {crescent::NewMarker("pin", "late")});
    Check(crescent::MarkersAreWanted() && crescent::ReadRemovalMarkers(prefs.get()).size() == 1, "a role that starts: markers are written again");
    crescent::NoteThisComputerDoesNotSync();
    Check(crescent::MarkersAreWanted(), "and a late 'does not sync' does not take that back");
    prefs->ClearPref(crescent::kRemovalMarkersPref);
    std::vector<crescent::removals::Marker> many;
    for (size_t i = 0; i < crescent::kMaxMarkers + 10; ++i) many.push_back(crescent::NewMarker("pin", "m" + std::to_string(i)));
    crescent::AddMarkers(prefs.get(), many);
    const auto kept = crescent::ReadRemovalMarkers(prefs.get());
    Check(kept.size() == crescent::kMaxMarkers && kept.front().thing == "m10" && kept.back().thing == "m" + std::to_string(crescent::kMaxMarkers + 9), "no more than kMaxMarkers, the oldest go");
    prefs->ClearPref(crescent::kRemovalMarkersPref);
    crescent::RemovalLedger::SetLoadedPrefsSource(crescent::RemovalLedger::PrefsSource());
  }
  // Finding 3 and 9: the import's pages that wait to become pins (the Hub may have them as pins) get a marker when the PERSON removes them (Remove, a deleted Space, Undo import), and none when the apply round or a rollback does.
  {
    const auto uuid = [](int n) { return std::string("00000000-0000-4000-8000-0000000000") + (n < 10 ? "0" : "") + std::to_string(n); };
    const auto library = [&](bool first_removed, bool second_made) {
      base::ListValue nodes;
      for (int n : {1, 2}) {
        base::DictValue node = base::DictValue().Set("id", uuid(n)).Set("space_id", uuid(10)).Set("parent_id", "").Set("title", "t").Set("category", "saved").Set("source_key", "k" + std::to_string(n)).Set("kind", "tab").Set("url", "https://example.org/" + std::to_string(n)).Set("openable", true);
        if (n == 1 && first_removed) node.Set("removed", true);
        if (n == 2 && second_made) node.Set("materialized", true);
        nodes.Append(std::move(node));
      }
      base::ListValue spaces;
      spaces.Append(base::DictValue().Set("id", uuid(10)).Set("name", "s"));
      return base::DictValue().Set("version", 1).Set("spaces", std::move(spaces)).Set("nodes", std::move(nodes));
    };
    Check(crescent::IsValidImportedLibrary(library(false, false)), "the import fixture is a library");
    for (const Why why : {Why::kApplied, Why::kImported}) {
      prefs->ClearPref(crescent::kRemovalMarkersPref);
      prefs->SetDict(crescent::kImportedLibraryPref, library(false, false));
      crescent::SetImportedLibrary(prefs.get(), library(true, false), why);
      Check(crescent::ReadRemovalMarkers(prefs.get()).empty(), (std::string("an imported page removed for the reason ") + crescent::removals::WhyName(why) + " has no marker").c_str());
    }
    prefs->ClearPref(crescent::kRemovalMarkersPref);
    prefs->SetDict(crescent::kImportedLibraryPref, library(false, false));
    crescent::SetImportedLibrary(prefs.get(), library(true, false), Why::kPersonDeleted);
    Check(Things(prefs.get(), "pin") == std::set<std::string>({uuid(1)}), "a page the person removed has its marker, the other none");
    prefs->ClearPref(crescent::kRemovalMarkersPref);
    prefs->SetDict(crescent::kImportedLibraryPref, library(false, false));
    crescent::SetImportedLibrary(prefs.get(), base::DictValue(), Why::kPersonDeleted);
    Check(Things(prefs.get(), "pin") == std::set<std::string>({uuid(1), uuid(2)}) && prefs->GetDict(crescent::kImportedLibraryPref).empty(), "Undo import: every page it published unopened is deleted, the library is gone");
    prefs->ClearPref(crescent::kRemovalMarkersPref);
    prefs->SetDict(crescent::kImportedLibraryPref, library(false, true));
    crescent::SetImportedLibrary(prefs.get(), base::DictValue(), Why::kPersonDeleted);
    Check(Things(prefs.get(), "pin") == std::set<std::string>({uuid(1)}), "a page already made a pin of the browser is not the import's to delete");
    prefs->ClearPref(crescent::kImportedLibraryPref);
    prefs->ClearPref(crescent::kRemovalMarkersPref);
    MarkDeleted(prefs.get(), "pin", {"i1", "i2"});  // (as before this block, for the check below)
  }

  // Other correctness: an entry that is not a whole marker (an id the core refuses, "-" included, or one that is too long) is not used, is told, and stays in the list when the list is written again.
  {
    prefs->ClearPref(crescent::kRemovalMarkersPref);
    base::ListValue stored;
    stored.Append(base::DictValue().Set("id", "-").Set("thing", "bad1").Set("type", "pin"));
    stored.Append(base::DictValue().Set("id", std::string(40, 'x')).Set("thing", "bad2").Set("type", "pin"));
    stored.Append(base::DictValue().Set("id", "GOODONE").Set("thing", "good").Set("type", "pin"));
    prefs->SetList(crescent::kRemovalMarkersPref, std::move(stored));
    Check(crescent::ReadRemovalMarkers(prefs.get()).size() == 1 && crescent::InvalidMarkerCount() == 2, "the two entries that are not whole are not used, and are counted");
    MarkDeleted(prefs.get(), "pin", {"another"});  // (writes the list again)
    Check(prefs->GetList(crescent::kRemovalMarkersPref).size() == 4 && crescent::ReadRemovalMarkers(prefs.get()).size() == 2, "and the list written again still holds them");
    prefs->ClearPref(crescent::kRemovalMarkersPref);
    MarkDeleted(prefs.get(), "pin", {"i1", "i2"});  // (as before this block, for the check below)
  }

  // A marker has a random id of at most 29 characters of A-Za-z0-9_-, and the same thing never has two.
  for (const crescent::removals::Marker& marker : crescent::ReadRemovalMarkers(prefs.get())) Check(crescent::removals::ValidMarkerId(marker.id), "a marker's id can be carried");
  MarkDeleted(prefs.get(), "pin", {"i1"});
  Check(crescent::ReadRemovalMarkers(prefs.get()).size() == 2, "one marker for a thing");
}

// A Space that leaves goes from several lists. Each writer writes at once: a browser that ended between two of them would have the Space without its folders, and the next start, which finds it in both Profiles, would take the
// whole copy back. Together they are one write (ScopedOneRemoval).
class WritesSeen : public InMemoryPrefStore {
 public:
  void CommitPendingWrite(base::OnceClosure reply, base::OnceClosure synchronous) override {
    const base::Value *spaces = nullptr, *folders = nullptr, *markers = nullptr;
    const bool space = GetValue(crescent::kWorkspaceRegistryPref, &spaces) && base::ToString(*spaces).contains("\"s2\"");
    const bool folder = GetValue(crescent::kSidebarFoldersPref, &folders) && base::ToString(*folders).contains("\"f1\"");
    seen.push_back((space ? "Space " : "") + std::string(folder ? "folder " : "") + base::NumberToString(GetValue(crescent::kRemovalMarkersPref, &markers) ? markers->GetList().size() : 0));
    InMemoryPrefStore::CommitPendingWrite(std::move(reply), std::move(synchronous));
  }
  std::vector<std::string> seen;

 private:
  ~WritesSeen() override = default;
};
void ASpaceLeavesInOneWrite() {
  using crescent::removals::Why;
  for (const bool together : {false, true}) {
    auto registry = base::MakeRefCounted<PrefRegistrySimple>();
    registry->RegisterDictionaryPref(crescent::kWorkspaceRegistryPref);
    registry->RegisterDictionaryPref(crescent::kSidebarFoldersPref);
    registry->RegisterListPref(crescent::kRemovalMarkersPref);
    registry->RegisterDictionaryPref(crescent::kImportedLibraryPref);
    auto store = base::MakeRefCounted<WritesSeen>();
    PrefServiceFactory factory;
    factory.set_user_prefs(store);
    std::unique_ptr<PrefService> prefs = factory.Create(registry);
    prefs->SetDict(crescent::kWorkspaceRegistryPref, Records("spaces", {{"s1", ""}, {"s2", ""}}));
    prefs->SetDict(crescent::kSidebarFoldersPref, Records("folders", {{"f1", "s2"}}));
    {
      std::optional<crescent::ScopedOneRemoval> one;
      if (together) one.emplace(prefs.get());
      crescent::SetSidebarFolders(prefs.get(), base::DictValue(), Why::kPersonDeleted);
      crescent::SetSpaceRegistry(prefs.get(), Records("spaces", {{"s1", ""}}), Why::kPersonDeleted);
      crescent::AddMarkers(prefs.get(), {crescent::NewMarker(crescent::removals::kPin, "p1", prefs.get())});
      crescent::CommitRemoval(prefs.get());
      if (together) Check(store->seen.empty(), "nothing is written while the rest is still there");
    }
    if (together) Check(store->seen == std::vector<std::string>({"3"}), "the Space, its folder and all their markers leave in one write");
    else Check(!store->seen.empty() && store->seen.front() == "Space 1", "(one by one, the first write has the Space without its folder: the test sees it)");
    crescent::CommitRemoval(prefs.get());
    Check(store->seen.size() == (together ? 2u : 4u), "and a removal after that is written at once again");
  }
}

// Finding 7: "finished" is what is on disk. A marker whose write is going or failed stays in the preferences, and a thing deleted again after an undo gets a marker of its own.
bool WaitFor(const std::function<bool()>& done, int rounds = 250) {
  for (int i = 0; i < rounds && !done(); ++i) {
    base::RunLoop loop;
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, loop.QuitClosure(), base::Milliseconds(20));
    loop.Run();
  }
  return done();
}
void TheLedgerSaysFinishedOnlyWhatIsOnDisk() {
  using crescent::RemovalLedger;
  base::ScopedTempDir dir;
  Check(dir.CreateUniqueTempDir(), "a folder for the ledger");
  const base::FilePath file = dir.GetPath().AppendASCII(crescent::kRemovalsFile);
  auto registry = base::MakeRefCounted<PrefRegistrySimple>();
  registry->RegisterListPref(crescent::kRemovalMarkersPref);
  PrefServiceFactory factory;
  factory.set_user_prefs(base::MakeRefCounted<InMemoryPrefStore>());
  std::unique_ptr<PrefService> prefs = factory.Create(registry);
  PrefService* raw_prefs = prefs.get();
  RemovalLedger::SetLoadedPrefsSource(base::BindRepeating([](PrefService* prefs) { return std::vector<PrefService*>{prefs}; }, raw_prefs));
  RemovalLedger* ledger = RemovalLedger::Get();
  ledger->Bind(file, "vault");
  Check(WaitFor([&] { return ledger->ready(); }), "the ledger is read");
  const auto marker = [](const char* id, const char* thing) {
    crescent::removals::Marker m;
    m.id = id;
    m.type = "pin";
    m.thing = thing;
    return m;
  };
  crescent::AddMarkers(prefs.get(), {marker("MARKERONE", "t1")});
  // The file cannot be written (a folder stands in its place): the marker ended twice is still in the preferences, and is not finished.
  Check(base::CreateDirectory(file), "the folder in the ledger file's place");
  ledger->Ended({"MARKERONE"});
  ledger->Ended({"MARKERONE"});
  WaitFor([&] { return false; }, 15);  // (the writes had their time)
  Check(crescent::ReadRemovalMarkers(prefs.get()).size() == 1 && !ledger->file().IsFinished("MARKERONE"), "a marker whose write failed is not dropped, however often it ended");
  Check(ledger->IsEnded("MARKERONE"), "it is known to have ended");
  // A thing deleted again meanwhile has a marker of its own.
  crescent::AddMarkers(prefs.get(), {marker("MARKERTWO", "t1")});
  Check(crescent::ReadRemovalMarkers(prefs.get()).size() == 2, "a second deletion of the same thing gets its own marker beside the first, which has ended and is not on disk yet");
  crescent::AddMarkers(prefs.get(), {marker("MARKERTHREE", "t5")});
  Check(crescent::ReadRemovalMarkers(prefs.get()).size() == 3, "and a marker that ended but whose write failed is never taken away by another deletion (the file says nothing of it yet)");
  // The place is free: the next look ends it, writes it, and only then it is dropped (the second marker is not).
  Check(base::DeletePathRecursively(file), "the folder removed");
  ledger->Ended({"MARKERONE"});
  Check(WaitFor([&] { return ledger->file().IsFinished("MARKERONE"); }), "the file says it is finished once it was written");
  std::string text;
  Check(base::ReadFileToString(file, &text) && text.find("MARKERONE") != std::string::npos, "and it is on disk");
  Check(WaitFor([&] { return crescent::ReadRemovalMarkers(prefs.get()).size() == 2; }) && crescent::ReadRemovalMarkers(prefs.get())[0].id == "MARKERTWO", "the ended marker is dropped after its write, the new ones stay");
  ledger->Unbind();
  RemovalLedger::SetLoadedPrefsSource(RemovalLedger::PrefsSource());
}

// Two Profiles made by the same import can have things with the same ids, and both can be moved away at once.
void EachMoveNamesItsOwnThings() {
  auto registry = base::MakeRefCounted<PrefRegistrySimple>();
  PrefServiceFactory factory;
  factory.set_user_prefs(base::MakeRefCounted<InMemoryPrefStore>());
  const std::unique_ptr<PrefService> a = factory.Create(registry), b = factory.Create(registry);
  crescent::ScopedMovedAway from_a(a.get(), {{"folder", "one"}}, "pc");
  {
    crescent::ScopedMovedAway from_b(b.get(), {{"folder", "two"}}, "pd");
    Check(crescent::NewMarker("folder", "folder", a.get()).to == "one" && crescent::NewMarker("folder", "folder", b.get()).to == "two", "each says where its own went");
  }
  Check(crescent::NewMarker("folder", "folder", a.get()).to == "one" && crescent::NewMarker("folder", "folder", b.get()).to.empty(), "and the end of one is not the end of the other");
}

int main() {
  base::AtExitManager at_exit;
  base::SingleThreadTaskExecutor executor;
  base::ThreadPoolInstance::CreateAndStartWithDefaultParams("prefs_on_disk_smoke");
  base::ScopedTempDir dir;
  Check(dir.CreateUniqueTempDir(), "a folder");
  const base::FilePath file = dir.GetPath().AppendASCII("Preferences");
  auto registry = base::MakeRefCounted<PrefRegistrySimple>();
  registry->RegisterListPref(kPins);
  registry->RegisterListPref(kRemoved);
  registry->RegisterDictionaryPref(kSpaces);
  registry->RegisterDictionaryPref(kUnset);
  registry->RegisterStringPref(kName, "");
  PrefServiceFactory factory;
  factory.set_user_prefs(base::MakeRefCounted<JsonPrefStore>(file));
  std::unique_ptr<PrefService> prefs = factory.Create(registry);

  Check(Commit(prefs.get(), file), "nothing kept: nothing to lose, also with no file");
  prefs->SetList(kPins, Pins({"a"}));
  Check(Commit(prefs.get(), file), "a pin written is on disk");
  // A look at a few records: whatever else changes in the same list meanwhile.
  Check(Holds(prefs.get(), file, "a") == true && Holds(prefs.get(), file, "q") == false, "a look says what the file holds");
  // (Another pin is written before the file is looked at: nothing answers before the loop runs. The check of the whole list then says that it is not as it was.)
  const auto another = [&] {
    prefs->SetList(kPins, Pins({"a", "z"}));
    prefs->CommitPendingWrite();
    std::string bytes;
    for (int i = 0; i < 500 && !(base::ReadFileToString(file, &bytes) && bytes.find("example.org/z") != std::string::npos); ++i) base::PlatformThread::Sleep(base::Milliseconds(10));
    Check(bytes.find("example.org/z") != std::string::npos, "the other pin is in the file");
  };
  Check(Holds(prefs.get(), file, "a", another) == true, "another change of the list meanwhile is no failure");
  prefs->SetList(kPins, Pins({"a"}));
  Check(Commit(prefs.get(), file), "back to one pin");
  Check(!Missing({{prefs.get(), file}}, crescent::kCommitPatience, another).empty(), "where the whole list is compared it is one");
  Check(Holds(prefs.get(), file, "a", {}, base::TimeDelta()) == std::nullopt, "out of patience is told from a file that does not have it");
  prefs->SetList(kPins, Pins({"a"}));

  // The write fails from here: a folder stands where the file belongs. The commit's own reply still comes.
  Check(base::DeleteFile(file) && base::CreateDirectory(file), "the folder in the file's place");
  prefs->SetList(kPins, Pins({"a", "b"}));
  Check(Holds(prefs.get(), file, "b") == false, "a write that fails is seen by a look too");
  {
    base::RunLoop loop;
    prefs->CommitPendingWrite(loop.QuitClosure());
    loop.Run();
    Check(base::DirectoryExists(file), "CommitPendingWrite replies after a write that failed");
  }
  Check(!Commit(prefs.get(), file), "a write that failed is not reported as on disk");

  // The place is free again. Nothing in the preferences changed since the failed write, and it is made now all the same.
  Check(base::DeletePathRecursively(file), "the folder removed");
  Check(Commit(prefs.get(), file), "the next commit makes the write that failed");
  std::string text;
  Check(base::ReadFileToString(file, &text) && text.find("example.org/b") != std::string::npos, "both pins are in the file");

  prefs->SetList(kRemoved, Pins({"a"}));
  prefs->SetList(kPins, Pins({"b"}));
  Check(Commit(prefs.get(), file), "a removal and its marker are on disk");

  // What an apply round asks of a joined computer's Profile before it counts (mac_sync.cc: CommitProfilesVerified): the pins are lists beside dictionaries and a string.
  prefs->SetDict(kSpaces, base::DictValue().Set("version", 1));
  prefs->SetString(kName, "Work");
  base::DictValue present;
  std::vector<std::string> absent;
  crescent::ExpectOnDisk(*prefs, {kSpaces, kUnset, kPins, kRemoved, kName, "crescent.not_registered"}, &present, &absent);
  Check(present.size() == 4 && present.Find(kPins) && present.Find(kPins)->is_list() && present.Find(kSpaces) && present.Find(kSpaces)->is_dict(), "the values that are set, each as it is registered");
  Check(absent == std::vector<std::string>{kUnset}, "and the one that is not is to be absent");
  Check(Commit(prefs.get(), file), "written");
  Check(crescent::VerifyPreferencesAndAbsent(file, present, absent), "and the file holds them as expected, lists included");

  // Two Profiles, one of which cannot be written: only that one is named.
  const base::FilePath other_file = dir.GetPath().AppendASCII("Other");
  Check(base::CreateDirectory(other_file), "the folder in the other file's place");
  PrefServiceFactory other_factory;
  other_factory.set_user_prefs(base::MakeRefCounted<JsonPrefStore>(other_file));
  std::unique_ptr<PrefService> other = other_factory.Create(registry);
  other->SetList(kPins, Pins({"z"}));
  Check(Missing({{prefs.get(), file}, {other.get(), other_file}}) == std::set<base::FilePath>{other_file}, "the Profile that was not written, and not the other");

  // Out of patience before the files are read: everything counts as not written, and the late answer is dropped.
  Check(Missing({{prefs.get(), file}}, base::TimeDelta()) == std::set<base::FilePath>{file}, "a store that does not answer in time is not written");
  Check(Commit(prefs.get(), file), "and the next look finds it");

  other.reset();
  prefs.reset();
  ASpaceLeavesInOneWrite();
  EveryThingGetsItsOwnMarker();
  EachMoveNamesItsOwnThings();
  TheLedgerSaysFinishedOnlyWhatIsOnDisk();
  base::ThreadPoolInstance::Get()->Shutdown();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
