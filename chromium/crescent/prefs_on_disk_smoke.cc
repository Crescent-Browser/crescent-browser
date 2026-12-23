// Copyright 2026 Crescent Authors. MIT License.
// The commit that says whether the preferences reached the file (crescent/prefs_on_disk.h). A write is made to fail by a folder standing where the file belongs.
#include <cstdio>
#include <iostream>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/at_exit.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "base/run_loop.h"
#include "base/task/single_thread_task_executor.h"
#include "base/task/thread_pool/thread_pool_instance.h"
#include "base/values.h"
#include "components/prefs/json_pref_store.h"
#include "components/prefs/pref_registry_simple.h"
#include "components/prefs/pref_service.h"
#include "components/prefs/pref_service_factory.h"
#include "crescent/import_persistence.h"
#include "crescent/prefs_on_disk.h"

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

bool Commit(PrefService* prefs, const base::FilePath& file) {
  std::optional<bool> answer;
  base::RunLoop loop;
  crescent::CommitAndCheckOnDisk({{prefs, file}}, {kPins, kRemoved}, base::BindOnce(
      [](std::optional<bool>* answer, base::OnceClosure quit, bool on_disk) {
        *answer = on_disk;
        std::move(quit).Run();
      }, &answer, loop.QuitClosure()));
  loop.Run();
  return *answer;
}

}  // namespace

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

  // The write fails from here: a folder stands where the file belongs. The commit's own reply still comes.
  Check(base::DeleteFile(file) && base::CreateDirectory(file), "the folder in the file's place");
  prefs->SetList(kPins, Pins({"a", "b"}));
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

  prefs.reset();
  base::ThreadPoolInstance::Get()->Shutdown();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
