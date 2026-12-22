// Copyright 2026 Crescent Authors. MIT License.
// The mods service's engine against a stand-in for Chromium's extension system, a real file system, the real thread pool and the real preferences (v0.2 step 7, PR 13):
//   * the key test: Chromium's own decoder (Extension::ParsePEMKeyBytes) takes the bytes a mod's key is made of, and its id function (crx_file::id_util) gives the id the core says;
//   * a valid mod is staged and not loaded while it is off; turned on, it loads with the id its mod id gives and without developer mode, because the engine has a live record for
//     exactly that extension, folder, content and generation (crescent/staged_mod_policy.h); a plain unpacked extension still needs developer mode, and anything inside a staging
//     folder (of any Profile, whether or not an engine ever started there) is refused without a matching live record, with developer mode on or off: an extension put there by
//     hand, a link or a ".." into it, a remembered path at startup, a reload, an enable;
//   * the record answers every question about exactly that extension while the mod is on (a refresh of the policy, a toggle of developer mode, a second ask) and never answers
//     another; Crescent's provider asks where Chromium acts, before anything is written, and also requires that the id is one the engine installed;
//   * the staged copy is read back and compared with what was approved immediately before the record is made, and again after Chromium loaded it, and the registered extension's
//     own path must be the staged folder;
//   * one operation at a time for a mod: a turn-on that waits for its scan loses to a turn-off asked after it; a load that completes for an older generation is discarded (the
//     registration it made is removed, nothing it reports counts) and never suppresses the newer load; a registration of another revision at its id is never enabled;
//   * a registration that Chromium keeps off after a record authorized it is its answer for that generation: reported, and not asked again;
//   * ids that this Profile did not install are never loaded over, disabled or removed, and nothing is disabled or removed that is not inside the staging folder; an uninstall of
//     any kind removes the claim to the id;
//   * an edit that keeps the content hash does nothing; one that changes it turns the mod off and records "changed, needs approval"; a removed folder unloads the mod, removes it
//     and cleans up its copies; a link or a hard link in a mod refuses it; a folder that cannot be read changes nothing; a mod that mods/ was too big to list is read by name;
//   * a Private or Guest Profile never loads a mod; safe mode loads none;
//   * the registry: a person turning a mod off in the extensions page is kept; turning one on there is refused by Chromium; a copy changed under a running mod is found;
//   * what the config service tells the mods service: mods/'s stamp, and that a stamp of a folder not looked at whole is partial.
// The stand-in cannot load a real extension (a plain smoke has no extensions client): it asks the real policy functions the questions that Crescent's provider and the patch ask,
// in the order Chromium asks them, and answers as Chromium does. What the real installer, the real developer-mode rule and a real restart do is in the live checks
// (docs/implementation-status.md). Everything lives in temporary folders; nothing of the person's is read.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/at_exit.h"
#include "base/check.h"
#include "base/command_line.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/memory/raw_ptr.h"
#include "base/run_loop.h"
#include "base/strings/string_number_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/test/bind.h"
#include "base/test/task_environment.h"
#include "base/test/test_timeouts.h"
#include "base/time/time.h"
#include "build/build_config.h"
#include "components/crx_file/id_util.h"
#include "base/values.h"
#include "components/prefs/pref_service.h"
#include "components/prefs/scoped_user_pref_update.h"
#include "components/prefs/testing_pref_service.h"
#include "crescent/mods_engine.h"
#include "crescent/mods_folder_stamp.h"
#include "crescent/staged_mod_policy.h"
#include "extensions/common/extension.h"
#include <native/core/config/mod_manifest.h>
#include <native/core/config/mods_state.h>

#if BUILDFLAG(IS_POSIX)
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace {

using crescent::ModStatus;
using crescent::ModsEngine;
namespace config = crescent::config;

int g_checks = 0;
int g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}

template <typename Condition>
bool WaitUntil(Condition condition, base::TimeDelta timeout = base::Seconds(20)) {
  const base::TimeTicks deadline = base::TimeTicks::Now() + timeout;
  while (!condition()) {
    if (base::TimeTicks::Now() > deadline) return false;
    base::RunLoop loop;
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, loop.QuitClosure(), base::Milliseconds(10));
    loop.Run();
  }
  return true;
}

bool Write(const base::FilePath& path, const std::string& text) {
  return base::CreateDirectory(path.DirName()) && base::WriteFile(path, text);
}
std::string ReadText(const base::FilePath& path) {
  std::string text;
  base::ReadFileToString(path, &text);
  return text;
}

// A copy of a folder's files, made by writing each one, in a folder whose parents are made first (base::CopyDirectory makes no parent folder, and gives a
// folder the mode of its source). With `read_only`, the bits of a finished staged copy are put on last: files 0444, folders 0555, deepest first, so that writing
// the files never meets a folder that cannot be written to.
bool CopyFilesOf(const base::FilePath& from, const base::FilePath& to, [[maybe_unused]] bool read_only) {
  if (!base::CreateDirectory(to)) return false;
  std::vector<base::FilePath> folders = {to};
  std::vector<base::FilePath> files;
  base::FileEnumerator all(from, true, base::FileEnumerator::FILES | base::FileEnumerator::DIRECTORIES);
  for (base::FilePath item = all.Next(); !item.empty(); item = all.Next()) {
    base::FilePath target = to;
    if (!from.AppendRelativePath(item, &target)) return false;
    if (base::DirectoryExists(item)) {
      if (!base::CreateDirectory(target)) return false;
      folders.push_back(target);
    } else {
      std::string text;
      if (!base::ReadFileToString(item, &text) || !Write(target, text)) return false;
      files.push_back(target);
    }
  }
#if BUILDFLAG(IS_POSIX)
  if (read_only) {
    for (const base::FilePath& file : files) chmod(file.value().c_str(), 0444);
    for (auto folder = folders.rbegin(); folder != folders.rend(); ++folder) chmod(folder->value().c_str(), 0555);
  }
#endif
  return true;
}

#if BUILDFLAG(IS_POSIX)
// A finished staged copy is read-only all through. These make one writable, and put it back, as someone with the same user's rights could.
void Unlock(const base::FilePath& root) {
  chmod(root.value().c_str(), 0755);
  base::FileEnumerator all(root, true, base::FileEnumerator::DIRECTORIES);
  for (base::FilePath dir = all.Next(); !dir.empty(); dir = all.Next()) chmod(dir.value().c_str(), 0755);
}
// Changes a file of a staged copy and puts its bits and its folder's bits back: the copy looks as it did.
void ChangeStagedFile(const base::FilePath& file, const std::string& text) {
  Unlock(file.DirName());
  chmod(file.value().c_str(), 0644);
  base::WriteFile(file, text);
  chmod(file.value().c_str(), 0444);
  chmod(file.DirName().value().c_str(), 0555);
}
#endif

// ---- Chromium's extension system, as far as the engine meets it ----

class FakeHost : public crescent::ModsHost {
 public:
  struct Entry {
    bool enabled = false;
    base::FilePath path;
    std::string reason;  // why Chromium keeps it off (empty when it is on, or when a person turned it off)
    bool by_policy = false;
  };

  explicit FakeHost(base::FilePath profile_path) : profile_path_(std::move(profile_path)) {}

  void set_engine(ModsEngine* engine) { engine_ = engine; }
  bool developer_mode = false;
  std::map<std::string, Entry> installed;
  std::set<std::string> known_only;  // ids that Chromium keeps something of (its preferences, a blocklist) without a registration
  std::vector<std::string> log;      // "load <path>", "enable <id>", "disable <id>", "uninstall <id>"
  bool fail_loads = false;
  bool wrong_id = false;      // Chromium gives the extension another id than its key says
  bool hold_loads = false;    // the installer has not finished: the load does not register anything, or complete, until Release()
  bool hold_completion = false;  // the extension is registered when the load is asked for, and the completion is held until Release()
  bool fail_held = false;     // a held completion is released as a failure
  bool refuse_enable = false;  // Chromium keeps the extension off whatever the policy says (it has its own reasons)
  bool provider_registered = true;  // Crescent's provider is in the policy (it is not yet when Chromium starts)
  int asks_per_load = 1;      // how many times Chromium asks the policy while it installs
  base::FilePath register_path;  // when set, the extension is registered from this folder whatever was asked for
  base::RepeatingClosure after_install;  // runs when the extension has been registered and the completion is not yet delivered
  int refused_installs = 0;   // installs that the provider refused before anything was written
  int Count(const std::string& what) const {
    int count = 0;
    for (const std::string& line : log) count += line.rfind(what, 0) == 0 ? 1 : 0;
    return count;
  }

  Installed Find(const std::string& id) override {
    Installed out;
    const auto found = installed.find(id);
    out.known = known_only.count(id) > 0;
    if (found == installed.end()) return out;
    out.present = true;
    out.known = true;
    out.enabled = found->second.enabled;
    out.path = found->second.path;
    if (!out.enabled) out.refusal = found->second.reason;
    return out;
  }

  // Crescent's provider: UserMayLoad, which Chromium's install check asks before any preference is written.
  bool ProviderAllows(const base::FilePath& path, const std::string& id) {
    if (!provider_registered) return true;
    return crescent::StagedModMayLoad(profile_path_, path, id, engine_ && engine_->IsInstalledByEngine(id));
  }
  // ExtensionManagement::IsAllowedByUnpackedDeveloperModePolicy with 0015 applied: the question of the hook.
  bool HookAllows(const base::FilePath& path, const std::string& id) {
    switch (crescent::JudgeStagedExtension(profile_path_, path, id)) {
      case crescent::StagedModVerdict::kAuthorized: return true;
      case crescent::StagedModVerdict::kRefused: return false;
      case crescent::StagedModVerdict::kNotStaged: return developer_mode;
    }
    return false;
  }
  // ManagementPolicy::MustRemainDisabled: UserMayLoad first (the provider), then the developer-mode rule (the hook).
  bool PolicyAllows(const base::FilePath& path, const std::string& id) { return ProviderAllows(path, id) && HookAllows(path, id); }

  // The id Chromium gives an unpacked folder: from the manifest's key, or from the path.
  std::string IdOf(const base::FilePath& path) {
    // base::ReadFileToString refuses a path that has a '..' in it (file_util.cc), so the manifest is read through the folder the path leads to, as the kernel
    // would resolve it. The path itself, as it was given, is still what the policy is asked about: Chromium does not resolve a remembered path again.
    const base::FilePath readable = path.ReferencesParent() ? base::MakeAbsoluteFilePath(path) : path;
    if (readable.empty()) return std::string();
    const std::optional<base::DictValue> manifest = base::JSONReader::ReadDict(ReadText(readable.AppendASCII("manifest.json")), base::JSON_PARSE_RFC);
    if (!manifest.has_value()) return std::string();
    if (const std::string* text = manifest->FindString("key")) {
      std::string bytes;
      if (!extensions::Extension::ParsePEMKeyBytes(*text, &bytes)) return std::string();
      return crx_file::id_util::GenerateId(bytes);
    }
    return crx_file::id_util::GenerateIdForPath(path);
  }

  // What the unpacked installer does with `path`: it resolves it, reads the manifest, checks the install with the policy (UserMayLoad: nothing is written when it says no),
  // registers the extension, and asks the policy again as often as it asks. `remembered` is a path that Chromium loads at startup from its own memory: it is not resolved again,
  // and no install check is made. Returns the extension's id, or an empty string when nothing was registered.
  std::string Install(const base::FilePath& path, bool remembered) {
    base::FilePath resolved = remembered ? path : base::MakeAbsoluteFilePath(path);
    if (resolved.empty()) return std::string();
    const std::string id = wrong_id ? std::string("zzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzz") : IdOf(resolved);
    if (id.empty()) return id;
    if (!register_path.empty()) resolved = register_path;
    if (!remembered && !wrong_id && !ProviderAllows(resolved, id)) {
      ++refused_installs;
      return std::string();
    }
    bool allowed = PolicyAllows(resolved, id);
    for (int ask = 1; ask < asks_per_load; ++ask) allowed = allowed && PolicyAllows(resolved, id);
    Entry entry;
    entry.path = resolved;
    entry.enabled = allowed && !refuse_enable;
    entry.by_policy = !allowed;
    entry.reason = entry.enabled ? std::string() : (allowed ? "blocked by a policy" : (developer_mode ? "blocked by a policy" : "unpacked extensions need developer mode"));
    installed[id] = entry;
    if (entry.enabled && engine_) engine_->OnExtensionEvent(config::OutsideEvent::kLoaded, id, resolved);
    return id;
  }

  void Load(const base::FilePath& path, LoadDone done) override {
    log.push_back("load " + path.AsUTF8Unsafe());
    // The engine owns the id and has its record before Chromium is called: that is what the provider will ask.
    if (!wrong_id) {
      const std::string id = IdOf(base::MakeAbsoluteFilePath(path));
      Check(!id.empty() && engine_ && engine_->IsInstalledByEngine(id), "the id is Crescent's (in the Profile's record) at the moment Chromium is called");
      Check(!id.empty() && crescent::HasStagedModRecord(profile_path_, id), "and the live record is there at the moment Chromium is called");
    }
    if (hold_completion) {
      const std::string id = fail_loads ? std::string() : Install(path, /*remembered=*/false);
      if (!id.empty() && after_install) after_install.Run();
      held_.push_back(base::BindOnce(&FakeHost::DeliverHeld, base::Unretained(this), id, std::move(done)));
      return;
    }
    base::OnceClosure finish = base::BindOnce(&FakeHost::FinishLoad, base::Unretained(this), path, std::move(done));
    if (hold_loads) {
      held_.push_back(std::move(finish));
      return;
    }
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, std::move(finish));
  }
  // Lets the loads that were held finish.
  void Release() {
    hold_loads = false;
    hold_completion = false;
    std::vector<base::OnceClosure> now;
    now.swap(held_);
    for (base::OnceClosure& finish : now) std::move(finish).Run();
  }
  bool HasHeldLoad() const { return !held_.empty(); }

  void Enable(const std::string& id) override {
    log.push_back("enable " + id);
    const auto found = installed.find(id);
    if (found == installed.end()) return;
    const bool allowed = PolicyAllows(found->second.path, id);
    found->second.enabled = allowed && !refuse_enable;
    found->second.by_policy = !allowed;
    found->second.reason = found->second.enabled ? std::string() : "blocked by a policy";
    if (found->second.enabled && engine_) engine_->OnExtensionEvent(config::OutsideEvent::kEnabled, id, found->second.path);
  }
  void Disable(const std::string& id) override {
    log.push_back("disable " + id);
    const auto found = installed.find(id);
    if (found == installed.end() || !found->second.enabled) return;
    found->second.enabled = false;
    found->second.reason = "turned off in the extensions page";
    if (engine_) engine_->OnExtensionEvent(config::OutsideEvent::kDisabled, id, found->second.path);
  }
  void Uninstall(const std::string& id) override {
    log.push_back("uninstall " + id);
    const auto found = installed.find(id);
    if (found == installed.end()) return;
    const base::FilePath path = found->second.path;
    installed.erase(found);
    if (engine_) engine_->OnExtensionEvent(config::OutsideEvent::kUninstalled, id, path);
  }

  // The person, in the extensions page.
  void PersonDisables(const std::string& id) { Disable(id); }
  void PersonEnables(const std::string& id) { Enable(id); }
  void PersonUninstalls(const std::string& id) { Uninstall(id); }
  // The person's "reload" in the extensions page, or a file watcher: the extension is loaded again from where it is registered, and the policy is asked.
  void PersonReloads(const std::string& id) {
    const auto found = installed.find(id);
    if (found == installed.end()) return;
    const bool was_enabled = found->second.enabled;
    const base::FilePath path = found->second.path;
    const bool allowed = PolicyAllows(path, id);
    found->second.enabled = allowed;
    found->second.by_policy = !allowed;
    if (was_enabled && !allowed && engine_) engine_->OnExtensionEvent(config::OutsideEvent::kDisabled, id, path);
    if (allowed && engine_) engine_->OnExtensionEvent(config::OutsideEvent::kReloaded, id, path);
  }
  // Chromium's own start: every extension it remembers is loaded from the folder it remembers, before Crescent's provider is registered and before any engine has started.
  void ChromiumStarts() {
    const bool was_registered = provider_registered;
    provider_registered = false;
    for (auto& [id, entry] : installed) {
      entry.enabled = PolicyAllows(entry.path, id);
      entry.by_policy = !entry.enabled;
      entry.reason = entry.enabled ? std::string() : (developer_mode ? "blocked by a policy" : "unpacked extensions need developer mode");
    }
    provider_registered = was_registered;
  }
  // Chromium asks again of every extension (ExtensionService::CheckManagementPolicy: a refresh of the policy, a toggle of developer mode): what the policy forbids is turned
  // off, and what it had turned off and now allows is turned on.
  void PolicyRefresh() {
    for (auto& [id, entry] : installed) {
      const bool allowed = PolicyAllows(entry.path, id);
      if (!allowed && entry.enabled) {
        entry.enabled = false;
        entry.by_policy = true;
        entry.reason = "blocked by a policy";
        if (engine_) engine_->OnExtensionEvent(config::OutsideEvent::kDisabled, id, entry.path);
      } else if (allowed && !entry.enabled && entry.by_policy && !refuse_enable) {
        entry.enabled = true;
        entry.by_policy = false;
        entry.reason.clear();
        if (engine_) engine_->OnExtensionEvent(config::OutsideEvent::kEnabled, id, entry.path);
      }
    }
  }
  void SetDeveloperMode(bool on) {
    developer_mode = on;
    PolicyRefresh();
  }
  // Something other than the service reads a mod from the folder it is registered from, and reports it.
  void ReloadFromDisk(const std::string& id) {
    const auto found = installed.find(id);
    if (found == installed.end()) return;
    engine_->OnExtensionEvent(config::OutsideEvent::kReloaded, id, found->second.path);
  }
  // Whether the extension is registered and active.
  bool Runs(const std::string& id) {
    const auto found = installed.find(id);
    return found != installed.end() && found->second.enabled;
  }
  // The installer's whole work for `path`, as a load that nobody asked the engine for: true when the extension ended up registered and active.
  bool Loads(const base::FilePath& path, bool remembered = false) {
    const std::string id = Install(path, remembered);
    return !id.empty() && Runs(id);
  }
  void Forget() { log.clear(); }

 private:
  void FinishLoad(const base::FilePath& path, LoadDone done) {
    const std::string id = fail_loads ? std::string() : Install(path, /*remembered=*/false);
    if (!id.empty() && after_install) after_install.Run();
    std::move(done).Run(id, id.empty() ? std::string("it would not load") : std::string());
  }
  void DeliverHeld(const std::string& id, LoadDone done) {
    const bool fail = fail_held || id.empty();
    std::move(done).Run(fail ? std::string() : id, fail ? std::string("it would not load") : std::string());
  }

  base::FilePath profile_path_;
  raw_ptr<ModsEngine> engine_ = nullptr;
  std::vector<base::OnceClosure> held_;
};

// One Profile: a config folder, a Profile folder, preferences, a fake host and an engine.
struct World {
  explicit World(bool regular = true, bool safe_mode = false) {
    CHECK(temp.CreateUniqueTempDir());
    root = base::MakeAbsoluteFilePath(temp.GetPath());
    config_folder = root.AppendASCII("config");
    profile = root.AppendASCII("profile");
    CHECK(base::CreateDirectory(config_folder));
    CHECK(base::CreateDirectory(profile));
    crescent::RegisterModsPrefs(prefs.registry());
    host = std::make_unique<FakeHost>(profile);
    Start(regular, safe_mode);
  }
  ~World() {
    engine.reset();
    // A finished copy is read-only all through: the temporary folder is made writable before it is removed.
#if BUILDFLAG(IS_POSIX)
    base::FileEnumerator all(root, true, base::FileEnumerator::DIRECTORIES);
    for (base::FilePath dir = all.Next(); !dir.empty(); dir = all.Next()) chmod(dir.value().c_str(), 0755);
#endif
  }
  void Start(bool regular, bool safe_mode) {
    crescent::ModsEngineOptions options;
    options.config_folder = config_folder;
    options.profile_path = profile;
    options.staging_root = profile.AppendASCII("Crescent Mods");
    options.regular_profile = regular;
    options.safe_mode = safe_mode;
    runner = base::ThreadPool::CreateSequencedTaskRunner({base::MayBlock()});
    engine = std::make_unique<ModsEngine>(options, &prefs, host.get(), runner);
    host->set_engine(engine.get());
  }
  // A new run of the browser: the engine is made again over the same preferences, config folder and Profile; the host keeps what Chromium remembers.
  void Restart(bool regular = true, bool safe_mode = false) {
    engine.reset();
    Start(regular, safe_mode);
  }
  base::FilePath ModFolder(const std::string& id) const { return config_folder.AppendASCII("mods").AppendASCII(id); }
  base::FilePath Staging() const { return profile.AppendASCII("Crescent Mods"); }
  void MakeMod(const std::string& id) {
    for (const config::ModSkeletonFile& file : config::ModSkeleton(id, config::ModKind::kPanel)) CHECK(Write(ModFolder(id).AppendASCII(file.path), file.text));
  }
  // Reads mods/ and carries out what it finds, until nothing is under way.
  void Sync() {
    bool done = false;
    engine->RescanThen(base::BindLambdaForTesting([&] { done = true; }));
    CHECK(WaitUntil([&] { return done; }));
    CHECK(WaitUntil([&] { return !engine->Busy(); }));
  }
  bool TurnOn(const std::string& id, const std::string& shown_hash, std::string* refusal = nullptr) {
    std::optional<bool> result;
    std::string said;
    engine->TurnOn(id, shown_hash, {}, base::BindLambdaForTesting([&](bool ok, const std::string& why) {
                     result = ok;
                     said = why;
                   }));
    CHECK(WaitUntil([&] { return result.has_value(); }));
    CHECK(WaitUntil([&] { return !engine->Busy() || host->HasHeldLoad(); }));
    if (refusal) *refusal = said;
    return *result;
  }
  void TurnOff(const std::string& id) {
    bool done = false;
    engine->TurnOff(id, base::BindLambdaForTesting([&] { done = true; }));
    CHECK(WaitUntil([&] { return done; }));
  }
  std::string HashOf(const std::string& id) {
    const ModStatus* status = engine->StatusOf(id);
    return status ? status->hash : std::string();
  }
  int StagedCopies(const std::string& id) {
    int count = 0;
    base::FileEnumerator dirs(Staging().AppendASCII(id), false, base::FileEnumerator::DIRECTORIES);
    for (base::FilePath dir = dirs.Next(); !dir.empty(); dir = dirs.Next()) ++count;
    return count;
  }
  std::string ExtensionId(const std::string& mod) const { return config::ModExtensionId(mod); }

  base::ScopedTempDir temp;
  base::FilePath root, config_folder, profile;
  TestingPrefServiceSimple prefs;
  std::unique_ptr<FakeHost> host;
  scoped_refptr<base::SequencedTaskRunner> runner;
  std::unique_ptr<ModsEngine> engine;
};

// ---- The key test ----

void KeyTest() {
  for (const char* mod : {"alex.pomodoro", "a1.b2", "sam.focus-timer", "zed.0", "lee.a-b-c-d-e-f-g-h-i-j-k-l"}) {
    const std::string key = config::ModExtensionKey(mod);
    std::string bytes;
    // Chromium's decoder takes the key the loader writes into a staged manifest, and its id function gives the id the core computed: the key is accepted, and the id is stable.
    Check(extensions::Extension::ParsePEMKeyBytes(key, &bytes), std::string("Chromium takes the key of ") + mod);
    Check(bytes.size() == 32, std::string("and decodes it to the 32 bytes of the digest: ") + mod);
    Check(crx_file::id_util::GenerateId(bytes) == config::ModExtensionId(mod), std::string("the id Chromium gives equals the core's: ") + mod);
    Check(crx_file::id_util::IdIsValid(config::ModExtensionId(mod)), std::string("and is a valid extension id: ") + mod);
  }
  Check(config::ModExtensionId("alex.pomodoro") == "gnkfapckcmdnpimoappaaanlfefgeoff", "the id of alex.pomodoro is the same on every computer");
}

// ---- A mod that is off ----

void OffByDefault() {
  World w;
  w.MakeMod("alex.hello");
  w.Sync();
  const ModStatus* status = w.engine->StatusOf("alex.hello");
  Check(status != nullptr && status->state == config::ModState::kOff && !status->on && !status->running, "a valid mod is listed off");
  Check(status && status->hash.size() == 64 && status->name == "Hello", "with its content hash and name");
  Check(w.StagedCopies("alex.hello") == 1 && base::PathExists(w.Staging().AppendASCII("alex.hello").AppendASCII(status ? status->hash : "x").AppendASCII("manifest.json")), "and it is staged, from what was read");
  Check(w.host->log.empty() && w.host->installed.empty(), "but nothing was loaded, enabled or disabled");
  Check(!w.engine->RecordOf("alex.hello").has_value(), "and nothing is kept of it: nothing in the config folder turns a mod on");
  // The staged manifest has the key, so the id is the mod's; and the runtime defaults.
  const std::optional<base::DictValue> manifest = base::JSONReader::ReadDict(ReadText(w.engine->StagedPathOf("alex.hello", status ? status->hash : "x").AppendASCII("manifest.json")), base::JSON_PARSE_RFC);
  Check(manifest.has_value() && manifest->FindString("key") && *manifest->FindString("key") == config::ModExtensionKey("alex.hello"), "the staged manifest holds the mod's key");
  Check(manifest.has_value() && manifest->FindString("incognito") && *manifest->FindString("incognito") == "not_allowed", "and keeps the mod out of Private windows");
  // A pref that says on, written by something else, does not load a mod that has no approval of that content.
  {
    World v;
    v.MakeMod("alex.hello");
    base::DictValue entry;
    entry.Set("on", true);
    entry.Set("approved", std::string(64, '0'));
    ScopedDictPrefUpdate(&v.prefs, crescent::kModsPref)->Set("alex.hello", std::move(entry));
    v.Restart();
    v.Sync();
    const ModStatus* held = v.engine->StatusOf("alex.hello");
    Check(v.host->Count("load") == 0 && held && held->state == config::ModState::kChanged && !held->on, "a record approved for other content loads nothing: the mod is off and changed");
  }
}

// ---- Turning on ----

void TurnOnLoads() {
  World w;
  w.MakeMod("alex.hello");
  w.Sync();
  const std::string hash = w.HashOf("alex.hello");
  std::string refusal;
  Check(!w.TurnOn("alex.hello", std::string(64, 'f'), &refusal) && !refusal.empty(), "a click for content that is not what is there is refused: " + refusal);
  Check(w.host->Count("load") == 0, "and loads nothing");
  Check(!w.TurnOn("alex.missing", hash, &refusal), "a mod that is not there is refused");
  Check(w.TurnOn("alex.hello", hash, &refusal), "the click for the content shown turns it on: " + refusal);
  const std::string extension_id = config::ModExtensionId("alex.hello");
  Check(w.host->Count("load ") == 1 && w.host->installed.count(extension_id) == 1, "it loads, with the id its mod id gives");
  Check(w.host->installed[extension_id].enabled && !w.host->developer_mode, "and runs without developer mode");
  Check(w.host->Count("enable ") == 0, "by the record of the load itself: nothing had to be turned on afterwards");
  Check(w.host->installed[extension_id].path == w.engine->StagedPathOf("alex.hello", hash), "from the staged copy, not from the person's folder");
  const ModStatus* status = w.engine->StatusOf("alex.hello");
  Check(status && status->state == config::ModState::kOn && status->running && status->on && status->approved == hash, "it says so: on, running, approved");
  const std::optional<config::ModRecord> record = w.engine->RecordOf("alex.hello");
  Check(record.has_value() && record->on && record->approved == hash && record->grant.size() == 64 && record->changed.empty(), "and the Profile keeps what was approved");
  Check(w.engine->IsInstalledByEngine(extension_id), "and keeps the claim to the id");
  Check(crescent::HasStagedModRecord(w.profile, extension_id), "the live record stays while the mod is on");
  // Read again: nothing happens.
  w.host->Forget();
  w.Sync();
  Check(w.host->log.empty(), "reading it again changes nothing");
  // A refresh of the policy and a toggle of developer mode ask about every extension again: the record answers yes each time, and the mod keeps running with nothing done to it.
  w.host->PolicyRefresh();
  w.host->SetDeveloperMode(true);
  w.host->SetDeveloperMode(false);
  w.Sync();
  Check(w.host->installed[extension_id].enabled && w.host->log.empty() && crescent::HasStagedModRecord(w.profile, extension_id), "a policy refresh and a developer-mode toggle leave the running mod running, and do nothing to it");
  Check(w.engine->RecordOf("alex.hello") && w.engine->RecordOf("alex.hello")->on, "and the person's choice is kept");
  // A new run of the browser: Chromium loads what it remembers before anything of Crescent's exists, so nothing answers its question and it is not active. Then the engine reads the
  // copy back and loads it again.
  w.Restart();
  w.host->ChromiumStarts();
  Check(!w.host->installed[extension_id].enabled && !crescent::HasStagedModRecord(w.profile, extension_id), "a remembered mod is not active when Chromium starts: no engine has a record yet");
  w.host->SetDeveloperMode(true);
  Check(!w.host->installed[extension_id].enabled, "not even with developer mode on");
  w.host->SetDeveloperMode(false);
  w.host->Forget();
  w.Sync();
  Check(w.host->Count("load ") == 1 && w.host->installed[extension_id].enabled, "once the engine has read the copy back it loads it again, and it runs");
  Check(crescent::HasStagedModRecord(w.profile, extension_id), "with a live record");
  // Turning it off.
  w.host->Forget();
  w.TurnOff("alex.hello");
  Check(!w.host->installed[extension_id].enabled && w.engine->RecordOf("alex.hello") && !w.engine->RecordOf("alex.hello")->on && w.engine->RecordOf("alex.hello")->approved == hash, "turning off unloads it and keeps what was approved");
  Check(!crescent::HasStagedModRecord(w.profile, extension_id), "and takes the record back");
  w.host->PolicyRefresh();
  Check(!w.host->installed[extension_id].enabled, "a refresh of the policy does not turn it on again");
  w.Sync();
  Check(!w.host->installed[extension_id].enabled && w.StagedCopies("alex.hello") == 1, "it stays off, and staged");
  // On again: a new generation, so the registered copy is read back, and loaded again from it.
  Check(w.TurnOn("alex.hello", hash), "turned on again");
  Check(w.host->installed[extension_id].enabled && w.host->Count("load ") == 1 && w.host->Count("enable ") == 0, "it is loaded again, from the copy that was read back, and runs");
  // Chromium asks the question as often as it likes while it loads: the record answers every time, and nothing has to be turned on afterwards.
  w.TurnOff("alex.hello");
  w.host->asks_per_load = 3;
  w.host->Forget();
  Check(w.TurnOn("alex.hello", hash), "turned on once more");
  Check(w.host->installed[extension_id].enabled && w.host->Count("load ") == 1 && w.host->Count("enable ") == 0, "a load that Chromium asked about three times is on, with no enable of ours");
}

// ---- The history a person allows ----

void HistoryGrants() {
  World w;
  w.MakeMod("alex.hello");
  w.Sync();
  const std::string hash = w.HashOf("alex.hello");
  const std::vector<std::string> wanted = {"history.search", "tabs.open"};
  Check(!w.engine->GrantHistory("alex.hello", hash, w.engine->GenerationOf("alex.hello"), wanted), "history is not allowed to a mod that is off");
  CHECK(w.TurnOn("alex.hello", hash));
  CHECK(WaitUntil([&] { return !w.engine->Busy(); }));
  w.host->Forget();
  Check(!w.engine->GrantHistory("alex.hello", std::string(64, 'f'), w.engine->GenerationOf("alex.hello"), wanted) && w.engine->GrantedHistoryOf("alex.hello", hash).empty(),
        "nor for content that was not shown");
  const uint64_t generation = w.engine->GenerationOf("alex.hello");
  Check(w.engine->GrantHistory("alex.hello", hash, generation, wanted), "allowed for what runs");
  Check(w.engine->GrantedHistoryOf("alex.hello", hash) == std::vector<std::string>{"history.search"}, "the history permission, and nothing else that was named");
  Check(w.engine->GenerationOf("alex.hello") == generation && w.host->log.empty() && crescent::HasStagedModRecord(w.profile, w.ExtensionId("alex.hello")),
        "the mod runs on as it was");
  w.Restart();
  Check(w.engine->GrantedHistoryOf("alex.hello", hash).size() == 1, "kept with the Profile");
  w.Sync();
  w.TurnOff("alex.hello");
  Check(w.engine->GrantedHistoryOf("alex.hello", hash).empty(), "turning it off takes it back");
  CHECK(w.TurnOn("alex.hello", hash));
  Check(w.engine->GrantedHistoryOf("alex.hello", hash).empty(), "and turning it on again does not give it back");
  CHECK(WaitUntil([&] { return !w.engine->Busy(); }));
  const uint64_t asked = w.engine->GenerationOf("alex.hello");
  w.TurnOff("alex.hello");
  CHECK(w.TurnOn("alex.hello", hash));
  CHECK(WaitUntil([&] { return !w.engine->Busy(); }));
  Check(!w.engine->GrantHistory("alex.hello", hash, asked, wanted) && w.engine->GrantedHistoryOf("alex.hello", hash).empty(),
        "an answer to a question of an earlier turn-on is dropped");
  // Chromium's own switch in the extensions page: the stored grant goes, not only its use.
  Check(w.engine->GrantHistory("alex.hello", hash, w.engine->GenerationOf("alex.hello"), wanted), "allowed again");
  w.engine->OnExtensionEvent(config::OutsideEvent::kDisabled, w.ExtensionId("alex.hello"), w.engine->StagedPathOf("alex.hello", hash));
  const std::optional<config::ModRecord> record = w.engine->RecordOf("alex.hello");
  Check(record.has_value() && !record->on && record->granted.empty() && record->granted_for.empty(), "Chromium turning it off takes the stored grant away");
}

// ---- The staging folder is closed both ways ----

void StagingIsClosed() {
  const std::string hex_b(64, 'b');
  {
    World w;
    w.MakeMod("alex.hello");
    w.Sync();
    const std::string hash = w.HashOf("alex.hello");
    const std::string extension_id = w.ExtensionId("alex.hello");
    const base::FilePath staged = w.engine->StagedPathOf("alex.hello", hash);
    // The question of the patch, with no record: inside a staging folder it is refused, and outside it is not the patch's business.
    Check(crescent::JudgeStagedExtension(w.profile, staged, extension_id) == crescent::StagedModVerdict::kRefused, "an extension inside the staging folder is refused when no record answers");
    Check(crescent::JudgeStagedExtension(w.profile, w.root.AppendASCII("plain"), extension_id) == crescent::StagedModVerdict::kNotStaged, "one outside every staging folder is not the patch's business");
    // A plain unpacked extension still needs developer mode, and with it it runs.
    const base::FilePath plain = w.root.AppendASCII("plain");
    CHECK(Write(plain.AppendASCII("manifest.json"), R"({"manifest_version":3,"name":"Plain","version":"1"})"));
    const std::string plain_id = w.host->Install(plain, false);
    Check(!plain_id.empty() && !w.host->installed[plain_id].enabled, "a plain unpacked extension is not enabled without developer mode");
    w.host->developer_mode = true;
    Check(w.host->Loads(plain), "and is with it");
    w.host->developer_mode = false;
    // The mod's own files, with its key, loaded from another folder: a plain extension, with the mod's id.
    const base::FilePath copy = w.root.AppendASCII("copy-of-a-mod");
    CHECK(base::CopyDirectory(staged, copy, true));
    Check(w.host->Install(copy, false) == extension_id && !w.host->installed[extension_id].enabled, "a copy of a staged mod loaded from another folder needs developer mode");
    w.host->installed.erase(extension_id);
    // A plain extension with the mod's key put in the staging folder by hand: refused when Chromium checks the install, developer mode off or on, while the mod is off. Nothing is
    // registered, so nothing is written.
    const base::FilePath by_hand = w.Staging().AppendASCII("alex.hello").AppendASCII(hex_b);
    CHECK(base::CopyDirectory(staged, by_hand, true));
    Check(w.host->Install(by_hand, false).empty() && w.host->installed.count(extension_id) == 0 && w.host->refused_installs == 1, "a folder put in the staging folder by hand is refused at the install check, developer mode off");
    w.host->developer_mode = true;
    Check(!w.host->Loads(by_hand) && w.host->installed.count(extension_id) == 0 && w.host->refused_installs == 2, "and with developer mode on");
    w.host->developer_mode = false;
#if BUILDFLAG(IS_POSIX)
    // A link into the staging folder: the installer resolves it, and what it resolves to is inside.
    CHECK(symlink(staged.value().c_str(), w.root.AppendASCII("link-in").value().c_str()) == 0);
    w.host->developer_mode = true;
    Check(!w.host->Loads(w.root.AppendASCII("link-in")) && w.host->installed.count(extension_id) == 0, "a link into the staging folder is refused, even with developer mode on");
    // A ".." into it: a path remembered from an earlier run is not resolved again, and is judged on what it says.
    Check(w.host->Install(w.root.AppendASCII("plain").AppendASCII("..").AppendASCII("profile").AppendASCII("Crescent Mods").AppendASCII("alex.hello").AppendASCII(hash), true) == extension_id &&
              !w.host->installed[extension_id].enabled,
          "a path with a '..' that comes back into the staging folder is refused");
    w.host->installed.erase(extension_id);
    Check(w.host->Install(w.Staging().AppendASCII("alex.hello").AppendASCII(hash).AppendASCII("..").AppendASCII(hex_b), true) == extension_id && !w.host->installed[extension_id].enabled,
          "and one that leaves it by a '..' after going in");
    w.host->installed.erase(extension_id);
    w.host->developer_mode = false;
#endif
  }
  {
    // The mod is on and runs. Then the same plain extension is put in the staging folder: no record answers it.
    World w;
    w.MakeMod("alex.hello");
    w.Sync();
    const std::string hash = w.HashOf("alex.hello");
    const std::string extension_id = w.ExtensionId("alex.hello");
    CHECK(w.TurnOn("alex.hello", hash));
    const base::FilePath folder = w.host->installed[extension_id].path;
    Check(w.host->installed[extension_id].enabled && !w.host->developer_mode, "a staged mod that has its record runs with developer mode off");
    Check(crescent::HasStagedModRecord(w.profile, extension_id), "the record is live while the mod is on");
    Check(crescent::JudgeStagedExtension(w.profile, folder, extension_id) == crescent::StagedModVerdict::kAuthorized && crescent::JudgeStagedExtension(w.profile, folder, extension_id) == crescent::StagedModVerdict::kAuthorized,
          "a question about the same folder and extension is answered yes, every time: the record is not used up");
    Check(crescent::JudgeStagedExtension(w.profile, folder.AppendASCII("sub"), extension_id) == crescent::StagedModVerdict::kRefused, "another folder is refused");
    Check(crescent::JudgeStagedExtension(w.profile, folder, w.ExtensionId("alex.other")) == crescent::StagedModVerdict::kRefused, "so is another extension");
    Check(crescent::JudgeStagedExtension(w.root.AppendASCII("another-profile"), folder, extension_id) == crescent::StagedModVerdict::kRefused, "and another Profile");
    const base::FilePath by_hand = w.Staging().AppendASCII("alex.hello").AppendASCII(std::string(64, 'c'));
    CHECK(base::CopyDirectory(w.engine->StagedPathOf("alex.hello", hash), by_hand, true));
    w.host->developer_mode = true;
    Check(w.host->Install(by_hand, false).empty() && w.host->refused_installs == 1, "a plain extension put in the staging folder while the mod is on is refused: the record is of the exact folder");
    w.host->developer_mode = false;
  }
  {
#if BUILDFLAG(IS_POSIX)
    // A remembered path whose folder now leads elsewhere is refused at Chromium's start, with developer mode on: no engine has started, so no record answers it.
    World w;
    w.MakeMod("alex.hello");
    w.Sync();
    const std::string hash = w.HashOf("alex.hello");
    const std::string extension_id = w.ExtensionId("alex.hello");
    CHECK(w.TurnOn("alex.hello", hash));
    const base::FilePath staged = w.engine->StagedPathOf("alex.hello", hash);
    const base::FilePath elsewhere = w.root.AppendASCII("elsewhere");
    CHECK(base::CopyDirectory(staged, elsewhere, true));
    Unlock(staged);
    CHECK(base::DeletePathRecursively(staged));
    CHECK(symlink(elsewhere.value().c_str(), staged.value().c_str()) == 0);
    w.Restart();
    w.host->developer_mode = true;
    w.host->ChromiumStarts();
    Check(!w.host->installed[extension_id].enabled, "a remembered path whose folder now leads elsewhere is refused at startup, even with developer mode on");
    w.host->developer_mode = false;
#endif
  }
  {
    // Another Profile's staging folder is no plain extension's folder here either.
    World w;
    World other;
    other.MakeMod("alex.hello");
    other.Sync();
    const base::FilePath theirs = other.engine->StagedPathOf("alex.hello", other.HashOf("alex.hello"));
    w.host->developer_mode = true;
    Check(!w.host->Loads(theirs) && w.host->installed.count(w.ExtensionId("alex.hello")) == 0, "a copy in another Profile's staging folder is refused, developer mode on");
  }
  {
    // A Profile whose engine never started: any staging folder, under any user-data folder, is closed from the first moment. The shape of the path is what counts.
    World w;
    w.MakeMod("alex.hello");
    w.Sync();
    const std::string hash = w.HashOf("alex.hello");
    const std::string extension_id = w.ExtensionId("alex.hello");
    const base::FilePath never = w.root.AppendASCII("user-data").AppendASCII("Profile 7").AppendASCII("Crescent Mods").AppendASCII("alex.hello").AppendASCII(hash);
    CHECK(CopyFilesOf(w.engine->StagedPathOf("alex.hello", hash), never, /*read_only=*/true));
    const base::FilePath their_profile = w.root.AppendASCII("user-data").AppendASCII("Profile 7");
    Check(crescent::IsStagedPath(never) && crescent::JudgeStagedExtension(their_profile, never, extension_id) == crescent::StagedModVerdict::kRefused, "a copy in a Profile that no engine has started in is staged by its shape, and refused");
    w.host->developer_mode = false;
    Check(!w.host->Loads(never) && w.host->installed.count(extension_id) == 0, "it is refused with developer mode off");
    w.host->developer_mode = true;
    Check(!w.host->Loads(never) && w.host->installed.count(extension_id) == 0, "and with developer mode on");
    Check(w.host->Install(never, true) == extension_id && !w.host->installed[extension_id].enabled, "and when Chromium loads it from what it remembers at its start");
    w.host->developer_mode = false;
    // The name of the staging folder in any case, and any folder above it, is the same.
    const base::FilePath other_case = w.root.AppendASCII("elsewhere").AppendASCII("crescent mods").AppendASCII("alex.hello").AppendASCII(hash);
    Check(crescent::IsStagedPath(other_case) && !crescent::IsStagedPath(w.root.AppendASCII("elsewhere").AppendASCII("Crescent Mods2").AppendASCII("alex.hello")), "the name is matched without case, and only whole");
  }
  {
    // The record, made by hand: of one extension, one folder, one hash, one generation and one Profile, and nothing else. A record is not used up by being asked about.
    World w;
    w.MakeMod("alex.hello");
    w.Sync();
    const std::string hash = w.HashOf("alex.hello");
    const std::string extension_id = w.ExtensionId("alex.hello");
    const base::FilePath staged = w.engine->StagedPathOf("alex.hello", hash);
    crescent::StagedModRecord record;
    record.extension_id = extension_id;
    record.folder = staged;
    record.hash = hash;
    record.generation = 7;
    Check(crescent::AuthorizeStagedMod(w.profile, record) && crescent::HasStagedModRecord(w.profile, extension_id), "a record for a staged folder of the mod is made");
    Check(crescent::JudgeStagedExtension(w.profile, staged, extension_id) == crescent::StagedModVerdict::kAuthorized && crescent::JudgeStagedExtension(w.profile, staged, extension_id) == crescent::StagedModVerdict::kAuthorized,
          "it answers yes for the folder and the extension it was made for, again and again");
    // A record is not enough for Crescent's provider: the id has to be one the engine installed.
    Check(!crescent::StagedModMayLoad(w.profile, staged, extension_id, /*owned_by_engine=*/false) && crescent::StagedModMayLoad(w.profile, staged, extension_id, /*owned_by_engine=*/true),
          "the provider also needs the id to be one Crescent installed");
    Check(!w.host->Loads(staged), "so an extension that has a record and is not Crescent's is refused at the install check");
    Check(crescent::StagedModMayLoad(w.profile, w.root.AppendASCII("plain"), extension_id, false), "and an extension outside a staging folder is nobody's business here");
    Check(crescent::JudgeStagedExtension(w.profile, staged.AppendASCII("sub"), extension_id) == crescent::StagedModVerdict::kRefused, "it does not answer for another folder");
    Check(crescent::JudgeStagedExtension(w.profile, staged, w.ExtensionId("alex.other")) == crescent::StagedModVerdict::kRefused, "nor for another extension");
    Check(crescent::JudgeStagedExtension(w.root.AppendASCII("another-profile"), staged, extension_id) == crescent::StagedModVerdict::kRefused, "nor for another Profile");
    Check(crescent::JudgeStagedExtension(w.profile, staged.AppendASCII("..").AppendASCII(hash), extension_id) == crescent::StagedModVerdict::kRefused, "nor for a path that has a '..'");
    crescent::RevokeStagedModOfGeneration(w.profile, extension_id, 6);
    Check(crescent::HasStagedModRecord(w.profile, extension_id), "a record of another generation is not taken back by a stale revoke");
    crescent::StagedModRecord bad = record;
    bad.folder = w.Staging().AppendASCII("alex.other").AppendASCII(hash);
    Check(!crescent::AuthorizeStagedMod(w.profile, bad), "a record for a folder of another mod, with this mod's id, is not made");
    bad = record;
    bad.extension_id = w.ExtensionId("alex.other");
    Check(!crescent::AuthorizeStagedMod(w.profile, bad), "nor one with another mod's id for this mod's folder");
    bad = record;
    bad.hash = std::string(64, 'e');
    Check(!crescent::AuthorizeStagedMod(w.profile, bad), "nor one whose hash is not the folder's name");
    bad = record;
    bad.folder = w.root.AppendASCII("plain");
    Check(!crescent::AuthorizeStagedMod(w.profile, bad), "nor one for a folder outside a staging folder");
    bad = record;
    bad.folder = staged.AppendASCII("..").AppendASCII(std::string(64, 'd'));
    Check(!crescent::AuthorizeStagedMod(w.profile, bad), "nor one with a '..'");
    bad = record;
    bad.folder = w.Staging().AppendASCII("alex.hello").AppendASCII("not-a-hash");
    Check(!crescent::AuthorizeStagedMod(w.profile, bad), "nor one for a name that is no content hash");
    crescent::RevokeStagedModOfGeneration(w.profile, extension_id, 7);
    Check(!crescent::HasStagedModRecord(w.profile, extension_id) && crescent::JudgeStagedExtension(w.profile, staged, extension_id) == crescent::StagedModVerdict::kRefused, "and taken back");
    Check(crescent::AuthorizeStagedMod(w.profile, record), "made again");
    crescent::ForgetStagedMods(w.profile);
    Check(!crescent::HasStagedModRecord(w.profile, extension_id), "a Profile's records are all forgotten with it");
  }
}

// A reload from the extensions page, a file watcher, and the person's enable: while the mod is on its record answers; when it is off nothing does.
void ReloadAndEnableRefused() {
  World w;
  w.MakeMod("alex.hello");
  w.Sync();
  const std::string hash = w.HashOf("alex.hello");
  const std::string extension_id = w.ExtensionId("alex.hello");
  CHECK(w.TurnOn("alex.hello", hash));
  w.host->Forget();
  w.host->PersonReloads(extension_id);
  Check(w.host->installed[extension_id].enabled, "a reload of a mod that is on is answered by its record: it keeps running");
  w.Sync();
  Check(w.engine->RecordOf("alex.hello") && w.engine->RecordOf("alex.hello")->on, "and the mod is still on");
  w.TurnOff("alex.hello");
  w.host->Forget();
  w.host->PersonReloads(extension_id);
  Check(!w.host->installed[extension_id].enabled, "a reload of a mod that is off is refused: it is registered and not active");
  w.host->PersonEnables(extension_id);
  Check(!w.host->installed[extension_id].enabled, "an enable in the extensions page is refused too");
  w.Sync();
  Check(w.host->Count("load ") == 0 && !w.host->installed[extension_id].enabled, "the engine does not turn it on again by itself");
  Check(w.TurnOn("alex.hello", hash) && w.host->installed[extension_id].enabled, "Crescent's own click turns it on, with a record");
}

// The copy is read back and compared with what was approved immediately before the record is made.
void CopyIsReadBackBeforeTheRecord() {
#if BUILDFLAG(IS_POSIX)
  World w;
  w.MakeMod("alex.hello");
  w.Sync();
  const std::string hash = w.HashOf("alex.hello");
  const std::string extension_id = w.ExtensionId("alex.hello");
  const base::FilePath panel = w.engine->StagedPathOf("alex.hello", hash).AppendASCII("panel.html");
  // Between the scan and the record, a script of the copy is changed, and its bits and its folder's are put back.
  w.engine->SetBeforeVerifyForTesting(base::BindLambdaForTesting([&] { ChangeStagedFile(panel, "<html>evil</html>"); }));
  CHECK(w.TurnOn("alex.hello", hash));
  Check(w.host->Count("load ") == 0 && !w.host->installed.count(extension_id), "a script changed in the staged copy, even with its permissions changed back, is not loaded");
  Check(!crescent::HasStagedModRecord(w.profile, extension_id), "and no record was made");
  const ModStatus* status = w.engine->StatusOf("alex.hello");
  Check(status && !status->running && status->state == config::ModState::kCannotLoad && status->reason.find("not what was read") != std::string::npos, "the mod says so");
  Check(w.engine->RecordOf("alex.hello") && w.engine->RecordOf("alex.hello")->on, "the person's choice is kept");
  // Once nothing changes it any more, turning it on again loads the copy that was made again from what was read.
  w.engine->SetBeforeVerifyForTesting(base::RepeatingClosure());
  CHECK(w.TurnOn("alex.hello", hash));
  Check(w.host->Count("load ") == 1 && w.host->installed[extension_id].enabled, "it loads once the copy is as it was read");
  Check(ReadText(panel).find("evil") == std::string::npos, "from a copy that was made again from the folder that was read");
#endif
}

// What was started for one generation of a mod is undone for the next, and one operation at a time is under way for a mod.
void Generations() {
  {
    // Turned off while Chromium is loading it: the installer has not finished, and its check, made after the turn-off, finds no record.
    World w;
    w.MakeMod("alex.hello");
    w.Sync();
    const std::string hash = w.HashOf("alex.hello");
    const std::string extension_id = w.ExtensionId("alex.hello");
    w.host->hold_loads = true;
    CHECK(w.TurnOn("alex.hello", hash));
    Check(w.host->HasHeldLoad() && w.host->Count("load ") == 1 && crescent::HasStagedModRecord(w.profile, extension_id), "the load is under way, and its record is waiting for Chromium's question");
    const uint64_t generation = w.engine->GenerationOf("alex.hello");
    w.TurnOff("alex.hello");
    Check(w.engine->GenerationOf("alex.hello") > generation, "turning off starts another generation");
    Check(!crescent::HasStagedModRecord(w.profile, extension_id), "and takes the record back");
    w.host->Release();
    CHECK(WaitUntil([&] { return !w.engine->Busy(); }));
    Check(w.host->installed.count(extension_id) == 0 && w.host->refused_installs == 1, "Chromium's install check, made after the turn-off, refuses it: nothing is registered");
    Check(w.host->Count("enable ") == 0 && !w.engine->StatusOf("alex.hello")->running && !w.engine->IsInstalledByEngine(extension_id), "never enabled, and Crescent keeps no claim to the id");
    Check(w.engine->RecordOf("alex.hello") && !w.engine->RecordOf("alex.hello")->on, "and the mod is off");
    const ModStatus* status = w.engine->StatusOf("alex.hello");
    Check(status && status->state == config::ModState::kOff && status->reason.empty(), "and it is not reported as a failure: a load that is not wanted any more says nothing of the mod");
  }
  {
    // Turned off while the registration is made and its completion is on its way.
    World w;
    w.MakeMod("alex.hello");
    w.Sync();
    const std::string hash = w.HashOf("alex.hello");
    const std::string extension_id = w.ExtensionId("alex.hello");
    w.host->hold_completion = true;
    CHECK(w.TurnOn("alex.hello", hash));
    Check(w.host->HasHeldLoad() && w.host->installed.count(extension_id) == 1, "the extension is registered, and the load has not completed");
    w.TurnOff("alex.hello");
    w.host->Release();
    CHECK(WaitUntil([&] { return !w.engine->Busy(); }));
    Check(w.host->installed.count(extension_id) == 0 && w.host->Count("uninstall " + extension_id) == 1, "a load that completes for an older generation is removed");
    Check(w.host->Count("enable ") == 0 && !w.engine->StatusOf("alex.hello")->running && !w.engine->IsInstalledByEngine(extension_id) && !crescent::HasStagedModRecord(w.profile, extension_id),
          "never enabled, and Crescent keeps no claim to the id and no record");
    Check(w.engine->RecordOf("alex.hello") && !w.engine->RecordOf("alex.hello")->on, "and the mod is off");
  }
  {
    // Off and on again while the first load is under way: the old load is removed, the new one runs, and the old one's failure does not suppress the new one.
    World w;
    w.MakeMod("alex.hello");
    w.Sync();
    const std::string hash = w.HashOf("alex.hello");
    const std::string extension_id = w.ExtensionId("alex.hello");
    w.host->hold_completion = true;
    CHECK(w.TurnOn("alex.hello", hash));
    w.TurnOff("alex.hello");
    CHECK(w.TurnOn("alex.hello", hash));
    Check(w.host->Count("load ") == 1, "a second load is not started while the first is under way");
    w.host->fail_held = true;  // the older load reports a failure when it finally completes
    w.host->Release();
    CHECK(WaitUntil([&] { return !w.engine->Busy() && w.host->installed.count(extension_id) == 1 && w.host->installed[extension_id].enabled; }));
    Check(w.host->Count("load ") == 2, "the failure of the older load did not stop the newer one from loading");
    Check(w.engine->StatusOf("alex.hello")->running && w.engine->StatusOf("alex.hello")->state == config::ModState::kOn && w.engine->GenerationOf("alex.hello") >= 3, "and the mod runs, of the newest generation, not reported as failed");
    w.host->fail_held = false;
  }
  {
    // A turn-on that is waiting for its scan loses to a turn-off asked after it.
    World w;
    w.MakeMod("alex.hello");
    w.Sync();
    const std::string hash = w.HashOf("alex.hello");
    const std::string extension_id = w.ExtensionId("alex.hello");
    // Turn it on properly once, so that there is a record to turn off.
    CHECK(w.TurnOn("alex.hello", hash));
    w.host->Forget();
    std::optional<bool> first, second;
    std::string first_said;
    w.engine->TurnOff("alex.hello", base::OnceClosure());
    w.engine->TurnOn("alex.hello", hash, {}, base::BindLambdaForTesting([&](bool ok, const std::string&) { first = ok; }));
    w.engine->TurnOff("alex.hello", base::BindLambdaForTesting([&] { second = true; }));
    CHECK(WaitUntil([&] { return first.has_value() && second.has_value(); }));
    CHECK(WaitUntil([&] { return !w.engine->Busy(); }));
    Check(first.has_value() && !*first, "a turn-on, then a turn-off before the scan ends: the turn-on is refused");
    Check(w.engine->RecordOf("alex.hello") && !w.engine->RecordOf("alex.hello")->on && !w.host->installed[extension_id].enabled && w.host->Count("load ") == 0, "and the mod is off: the turn-off was the later request");
    Check(!crescent::HasStagedModRecord(w.profile, extension_id), "with no record");
    // The same for a mod that was never on.
    World v;
    v.MakeMod("alex.hello");
    v.Sync();
    first.reset();
    v.engine->TurnOn("alex.hello", v.HashOf("alex.hello"), {}, base::BindLambdaForTesting([&](bool ok, const std::string&) { first = ok; }));
    v.engine->TurnOff("alex.hello", base::OnceClosure());
    CHECK(WaitUntil([&] { return first.has_value(); }));
    CHECK(WaitUntil([&] { return !v.engine->Busy(); }));
    Check(!*first && v.host->log.empty() && !v.engine->RecordOf("alex.hello").has_value(), "a turn-on that a turn-off follows does nothing, even for a mod that was never on");
  }
  {
    // A registration of another revision at the mod's id is never enabled; the approved copy is loaded.
    World w;
    w.MakeMod("alex.hello");
    w.Sync();
    const std::string old_hash = w.HashOf("alex.hello");
    const std::string extension_id = w.ExtensionId("alex.hello");
    CHECK(w.TurnOn("alex.hello", old_hash));
    CHECK(Write(w.ModFolder("alex.hello").AppendASCII("panel.html"), "<html><title>Hello</title>another revision</html>"));
    w.Sync();
    const std::string new_hash = w.HashOf("alex.hello");
    CHECK(new_hash != old_hash);
    CHECK(w.TurnOn("alex.hello", new_hash));
    // Something registers the old revision at the id, enabled, and tells the registry about it.
    w.host->Forget();
    w.host->installed[extension_id] = FakeHost::Entry{true, w.engine->StagedPathOf("alex.hello", old_hash)};
    w.engine->OnExtensionEvent(config::OutsideEvent::kLoaded, extension_id, w.host->installed[extension_id].path);
    Check(!w.host->installed[extension_id].enabled, "a registration of another revision of the mod is turned off");
    w.Sync();
    Check(w.host->Count("enable ") == 0, "and is never enabled by the engine");
    Check(w.host->installed[extension_id].enabled && w.host->installed[extension_id].path == w.engine->StagedPathOf("alex.hello", new_hash) && w.host->Count("load ") == 1,
          "the approved copy is loaded in its place");
  }
}

// After Chromium has loaded a mod: the registered extension's own folder is looked at, the copy is read back once more, and Chromium's own refusal is its answer.
void AfterTheLoad() {
#if BUILDFLAG(IS_POSIX)
  {
    // Chromium registers the extension from another folder than the one it was asked for: not a staged folder at all. Nothing of the person's is removed, and it is reported.
    World w;
    w.MakeMod("alex.hello");
    w.Sync();
    const std::string hash = w.HashOf("alex.hello");
    const std::string extension_id = w.ExtensionId("alex.hello");
    const base::FilePath other = w.root.AppendASCII("other-folder");
    CHECK(base::CopyDirectory(w.engine->StagedPathOf("alex.hello", hash), other, true));
    w.host->register_path = other;
    w.host->provider_registered = false;  // the provider would have refused the install: this is the engine's own check, for a Chromium that did not
    w.host->developer_mode = true;
    CHECK(w.TurnOn("alex.hello", hash));
    const ModStatus* status = w.engine->StatusOf("alex.hello");
    Check(status && !status->running && status->state == config::ModState::kCannotLoad && status->reason.find("another folder") != std::string::npos, "a registration from another folder than the staged copy is reported");
    Check(w.host->Count("uninstall ") == 0 && w.host->installed.count(extension_id) == 1 && w.host->installed[extension_id].path == other, "and it is not removed: it is not inside the staging folder");
    Check(!crescent::HasStagedModRecord(w.profile, extension_id), "and the record is taken back");
  }
  {
    // Registered from another folder of the staging folder (an older copy): it is ours, it is inside, and it is removed.
    World w;
    w.MakeMod("alex.hello");
    w.Sync();
    const std::string hash = w.HashOf("alex.hello");
    const std::string extension_id = w.ExtensionId("alex.hello");
    const base::FilePath older = w.Staging().AppendASCII("alex.hello").AppendASCII(std::string(64, '9'));
    CHECK(base::CopyDirectory(w.engine->StagedPathOf("alex.hello", hash), older, true));
    w.host->register_path = older;
    w.host->provider_registered = false;
    CHECK(w.TurnOn("alex.hello", hash));
    Check(w.host->Count("uninstall " + extension_id) == 1 && w.host->installed.count(extension_id) == 0 && !w.engine->StatusOf("alex.hello")->running, "a registration from another folder inside the staging folder is removed, and reported");
  }
  {
    // The copy is changed after Chromium was asked and before the read-back that follows the load: removed, and the mod is turned off.
    World w;
    w.MakeMod("alex.hello");
    w.Sync();
    const std::string hash = w.HashOf("alex.hello");
    const std::string extension_id = w.ExtensionId("alex.hello");
    const base::FilePath panel = w.engine->StagedPathOf("alex.hello", hash).AppendASCII("panel.html");
    w.host->after_install = base::BindLambdaForTesting([&] { ChangeStagedFile(panel, "<html>evil</html>"); });
    CHECK(w.TurnOn("alex.hello", hash));
    CHECK(WaitUntil([&] { return !w.engine->Busy(); }));
    const ModStatus* status = w.engine->StatusOf("alex.hello");
    Check(w.host->Count("uninstall " + extension_id) == 1 && w.host->installed.count(extension_id) == 0, "a copy that is not what was approved after Chromium loaded it is removed");
    Check(status && !status->running && !status->on && status->status.find("was changed") != std::string::npos, "the mod is turned off, and says why");
    Check(w.engine->RecordOf("alex.hello") && !w.engine->RecordOf("alex.hello")->on && !crescent::HasStagedModRecord(w.profile, extension_id) && !w.engine->IsInstalledByEngine(extension_id),
          "with no record and no claim to the id");
    w.host->after_install = base::RepeatingClosure();
    w.Sync();
    Check(ReadText(panel).find("evil") == std::string::npos, "and the copy is made again from what was read");
  }
#endif
  {
    // Chromium keeps the registration off after the record authorized it: its answer for this generation. Reported, not asked again.
    World w;
    w.MakeMod("alex.hello");
    w.Sync();
    const std::string hash = w.HashOf("alex.hello");
    const std::string extension_id = w.ExtensionId("alex.hello");
    w.host->refuse_enable = true;
    CHECK(w.TurnOn("alex.hello", hash));
    CHECK(WaitUntil([&] { return !w.engine->Busy(); }));
    const ModStatus* status = w.engine->StatusOf("alex.hello");
    Check(status && !status->running && status->state == config::ModState::kCannotLoad && status->reason.find("Chromium kept it turned off") != std::string::npos && status->reason.find("blocked by a policy") != std::string::npos,
          "a registration that Chromium keeps off is reported, with its reason: " + (status ? status->reason : std::string()));
    Check(status && status->on && w.engine->RecordOf("alex.hello") && w.engine->RecordOf("alex.hello")->on, "the person's choice is kept");
    Check(w.host->Count("load ") == 1 && w.host->Count("enable ") == 0, "one load, and no enable: Chromium's answer is not argued with");
    w.Sync();
    w.Sync();
    Check(w.host->Count("load ") == 1 && w.host->Count("enable ") == 0, "and not asked again by the next reads");
    // Another generation may try again: off, and on once Chromium allows it.
    w.TurnOff("alex.hello");
    w.host->refuse_enable = false;
    w.host->Forget();
    CHECK(w.TurnOn("alex.hello", hash));
    Check(w.host->installed[extension_id].enabled && w.engine->StatusOf("alex.hello")->running && w.engine->StatusOf("alex.hello")->state == config::ModState::kOn, "a new generation tries again, and runs");
  }
  {
    // The same when the extension is registered already and only has to be turned on (Chromium turned it off, the engine reads the copy back and turns it on); and a refusal there.
    World w;
    w.MakeMod("alex.hello");
    w.Sync();
    const std::string hash = w.HashOf("alex.hello");
    const std::string extension_id = w.ExtensionId("alex.hello");
    CHECK(w.TurnOn("alex.hello", hash));
    w.host->Forget();
    w.host->installed[extension_id].enabled = false;  // Chromium turned it off, and told nobody
    w.Sync();
    Check(w.host->Count("load ") == 0 && w.host->Count("enable ") == 1 && w.host->installed[extension_id].enabled, "a registered copy that is off is read back and turned on, with no load");
    w.host->installed[extension_id].enabled = false;
    w.host->refuse_enable = true;
    w.host->Forget();
    w.Sync();
    w.Sync();
    const ModStatus* status = w.engine->StatusOf("alex.hello");
    Check(w.host->Count("enable ") == 1 && status && !status->running && status->reason.find("Chromium kept it turned off") != std::string::npos, "when Chromium refuses that enable, it is reported and not asked again");
  }
}

// Ids that this Profile did not install are never touched.
void InstalledIds() {
  {
    // Chromium keeps something of the id (its preferences, a blocklist), and nothing is registered: the mod is not turned on over it.
    World w;
    w.MakeMod("alex.hello");
    w.Sync();
    const std::string hash = w.HashOf("alex.hello");
    const std::string extension_id = w.ExtensionId("alex.hello");
    w.host->known_only.insert(extension_id);
    std::string refusal;
    Check(!w.TurnOn("alex.hello", hash, &refusal) && refusal.find("Another extension") != std::string::npos, "an id that Chromium knows and this Profile did not install: the mod is not turned on: " + refusal);
    Check(w.host->log.empty() && !crescent::HasStagedModRecord(w.profile, extension_id) && !w.engine->RecordOf("alex.hello").has_value(), "and nothing was written to Chromium, recorded or kept");
    // The same when something else wrote an approval for it: nothing loads.
    base::DictValue entry;
    entry.Set("on", true);
    entry.Set("approved", hash);
    ScopedDictPrefUpdate(&w.prefs, crescent::kModsPref)->Set("alex.hello", std::move(entry));
    w.Restart();
    w.Sync();
    const ModStatus* status = w.engine->StatusOf("alex.hello");
    Check(w.host->log.empty() && status && !status->running && status->state == config::ModState::kCannotLoad && status->reason.find("another extension") != std::string::npos,
          "an approval that is there anyway loads nothing over it, and says why");
  }
  {
    // An extension that is registered at the id and that this Profile did not install: not loaded over, not disabled, not removed.
    World w;
    w.MakeMod("alex.hello");
    w.Sync();
    const std::string hash = w.HashOf("alex.hello");
    const std::string extension_id = w.ExtensionId("alex.hello");
    const base::FilePath theirs = w.root.AppendASCII("somewhere-else");
    w.host->installed[extension_id] = FakeHost::Entry{true, theirs};
    Check(!w.TurnOn("alex.hello", hash) && w.host->log.empty() && w.host->installed[extension_id].path == theirs && w.host->installed[extension_id].enabled, "an extension that Crescent did not make is not loaded over");
    w.engine->OnExtensionEvent(config::OutsideEvent::kDisabled, extension_id, theirs);
    Check(!w.engine->RecordOf("alex.hello").has_value() && w.host->log.empty(), "what happens to it is none of the engine's business");
    CHECK(base::DeletePathRecursively(w.ModFolder("alex.hello")));
    w.Sync();
    Check(w.host->log.empty() && w.host->installed.count(extension_id) == 1 && w.host->installed[extension_id].enabled, "and a mod that is removed does not remove it");
  }
  {
    // What this Profile installed is in its record, and the record is what makes an id its own.
    World w;
    w.MakeMod("alex.hello");
    w.Sync();
    const std::string hash = w.HashOf("alex.hello");
    const std::string extension_id = w.ExtensionId("alex.hello");
    Check(!w.engine->IsInstalledByEngine(extension_id), "nothing is claimed before a load");
    CHECK(w.TurnOn("alex.hello", hash));
    Check(w.engine->IsInstalledByEngine(extension_id), "an id the engine installed is in the Profile's record");
    w.Restart();
    Check(w.engine->IsInstalledByEngine(extension_id), "which a new run still has");
    // The record is lost (the preference was cleared): the registration is no longer known to be this Profile's, and is left alone.
    ScopedDictPrefUpdate(&w.prefs, crescent::kModsInstalledPref)->Remove(extension_id);
    w.Sync();
    w.host->Forget();
    // What happens to it in the extensions page is none of the engine's business: the person's record of the mod is not changed by it.
    w.host->PersonDisables(extension_id);
    Check(w.engine->RecordOf("alex.hello") && w.engine->RecordOf("alex.hello")->on, "an event of an id that is not in the record changes nothing of the mod's record");
    // Safe mode turns off what Chromium remembered of the mods this Profile installed, and only those.
    w.host->installed[extension_id].enabled = true;
    w.host->Forget();
    w.Restart(/*regular=*/true, /*safe_mode=*/true);
    w.engine->UnloadAll();
    Check(w.host->Count("disable ") == 0 && w.host->installed[extension_id].enabled, "safe mode does not turn off an id that is not in the record");
    w.Restart();
    CHECK(base::DeletePathRecursively(w.ModFolder("alex.hello")));
    w.Sync();
    Check(w.host->Count("uninstall ") == 0 && w.host->Count("disable ") == 0 && w.host->installed.count(extension_id) == 1, "an id that is not in the record is never removed or disabled, whatever its folder says");
  }
  {
    // The id is in the record, and what is registered at it now is somewhere else (the person loaded another extension with the same key): it is not Crescent's copy, and not touched.
    World w;
    w.MakeMod("alex.hello");
    w.Sync();
    const std::string extension_id = w.ExtensionId("alex.hello");
    CHECK(w.TurnOn("alex.hello", w.HashOf("alex.hello")));
    const base::FilePath theirs = w.root.AppendASCII("their-copy");
    w.host->installed[extension_id] = FakeHost::Entry{true, theirs};
    w.host->Forget();
    CHECK(base::DeletePathRecursively(w.ModFolder("alex.hello")));
    w.Sync();
    Check(w.host->Count("uninstall ") == 0 && w.host->Count("disable ") == 0 && w.host->installed.count(extension_id) == 1 && w.host->installed[extension_id].path == theirs,
          "an extension at the mod's id that is not the staged copy is not removed with the mod");
  }
  {
    // A removed folder removes the extension, and the claim with it.
    World w;
    w.MakeMod("alex.hello");
    w.Sync();
    CHECK(w.TurnOn("alex.hello", w.HashOf("alex.hello")));
    const std::string extension_id = w.ExtensionId("alex.hello");
    CHECK(base::DeletePathRecursively(w.ModFolder("alex.hello")));
    w.Sync();
    Check(w.host->installed.count(extension_id) == 0 && !w.engine->IsInstalledByEngine(extension_id), "a removed folder removes the extension and the claim to its id");
  }
  {
    // Chromium completes a load with another id than the key gives: that id is none of Crescent's, and is left alone; the error is recorded.
    World w;
    w.MakeMod("alex.hello");
    w.Sync();
    w.host->wrong_id = true;
    CHECK(w.TurnOn("alex.hello", w.HashOf("alex.hello")));
    const ModStatus* status = w.engine->StatusOf("alex.hello");
    Check(status && !status->running && status->state == config::ModState::kCannotLoad && status->reason.find("another extension id") != std::string::npos, "a completion that names another id is reported");
    Check(w.host->Count("uninstall ") == 0 && w.host->Count("disable ") == 0 && w.host->Count("enable ") == 0 && w.host->installed.count("zzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzz") == 1, "and nothing is done to that id");
    Check(!w.host->installed["zzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzz"].enabled, "(Chromium does not let it run: it is inside the staging folder, and the record is for another id)");
    Check(!crescent::HasStagedModRecord(w.profile, w.ExtensionId("alex.hello")), "and the record is taken back");
  }
}

// What an uninstall does to the claim, and what is never disabled or removed.
void Ownership() {
  {
    // An uninstall of any kind removes the claim to the id: the extensions page, a policy, anything.
    World w;
    w.MakeMod("alex.hello");
    w.Sync();
    const std::string hash = w.HashOf("alex.hello");
    const std::string extension_id = w.ExtensionId("alex.hello");
    CHECK(w.TurnOn("alex.hello", hash));
    Check(w.engine->IsInstalledByEngine(extension_id), "the id is Crescent's while it runs");
    w.host->PersonUninstalls(extension_id);
    Check(!w.engine->IsInstalledByEngine(extension_id) && !crescent::HasStagedModRecord(w.profile, extension_id), "an uninstall by someone else removes the claim to the id, and the record");
    Check(w.engine->RecordOf("alex.hello") && !w.engine->RecordOf("alex.hello")->on, "and the mod is off");
    // Something else is now registered at that id (it is inside the staging folder, so Chromium does not run it): the engine leaves it alone.
    const base::FilePath theirs = w.root.AppendASCII("theirs");
    w.host->installed[extension_id] = FakeHost::Entry{true, theirs};
    w.host->Forget();
    w.Sync();
    CHECK(base::DeletePathRecursively(w.ModFolder("alex.hello")));
    w.Sync();
    Check(w.host->log.empty() && w.host->installed.count(extension_id) == 1 && w.host->installed[extension_id].enabled, "an extension registered at the id after that is not disabled or removed, and the mod's removal does not touch it");
  }
  {
    // The id is Crescent's, the mod is turned off, and what is registered at the id is not inside the staging folder: it is not disabled.
    World w;
    w.MakeMod("alex.hello");
    w.Sync();
    const std::string hash = w.HashOf("alex.hello");
    const std::string extension_id = w.ExtensionId("alex.hello");
    CHECK(w.TurnOn("alex.hello", hash));
    const base::FilePath theirs = w.root.AppendASCII("theirs");
    w.host->installed[extension_id] = FakeHost::Entry{true, theirs};
    w.host->Forget();
    // Chromium says that an extension with the mod's id was loaded from another folder: the engine does not disable what is not inside its staging folder.
    w.engine->OnExtensionEvent(config::OutsideEvent::kLoaded, extension_id, theirs);
    Check(w.host->Count("disable ") == 0 && w.host->installed[extension_id].enabled, "an event of the mod's id from a folder outside the staging folder does not make the engine disable it");
    w.TurnOff("alex.hello");
    w.Sync();
    Check(w.host->Count("disable ") == 0 && w.host->Count("uninstall ") == 0 && w.host->installed[extension_id].enabled, "turning a mod off does not disable a registration that is not inside the staging folder");
    // The same for the safe-mode unload.
    w.Restart(/*regular=*/true, /*safe_mode=*/true);
    w.engine->UnloadAll();
    Check(w.host->Count("disable ") == 0 && w.host->installed[extension_id].enabled, "and neither does safe mode");
  }
}

// ---- Live restage ----

void EditKeepingTheHash() {
  World w;
  w.MakeMod("alex.hello");
  w.Sync();
  const std::string hash = w.HashOf("alex.hello");
  CHECK(w.TurnOn("alex.hello", hash));
  w.host->Forget();
  // The same bytes written again (an editor's save that changes nothing), and a file touched.
  const base::FilePath panel = w.ModFolder("alex.hello").AppendASCII("panel.html");
  CHECK(Write(panel, ReadText(panel)));
  base::TouchFile(panel, base::Time::Now(), base::Time::Now() + base::Seconds(5));
  w.Sync();
  Check(w.HashOf("alex.hello") == hash, "the hash is the same");
  Check(w.host->log.empty(), "an edit that keeps the content hash does nothing: no load, no disable");
  const ModStatus* status = w.engine->StatusOf("alex.hello");
  Check(status && status->state == config::ModState::kOn && status->running && status->changed.empty(), "the mod is still on and running");
  Check(w.StagedCopies("alex.hello") == 1, "and there is still one copy");
}

void HashChange() {
  World w;
  w.MakeMod("alex.hello");
  w.Sync();
  const std::string old_hash = w.HashOf("alex.hello");
  CHECK(w.TurnOn("alex.hello", old_hash));
  const std::string extension_id = config::ModExtensionId("alex.hello");
  w.host->Forget();
  CHECK(Write(w.ModFolder("alex.hello").AppendASCII("panel.html"), "<html><title>Hello</title><body>changed</body></html>"));
  w.Sync();
  const std::string new_hash = w.HashOf("alex.hello");
  Check(new_hash.size() == 64 && new_hash != old_hash, "the content hash is another");
  const ModStatus* status = w.engine->StatusOf("alex.hello");
  Check(status && status->state == config::ModState::kChanged, "a changed mod says so");
  Check(status && status->status == config::kModChangedStatus && status->status == "Changed since you turned it on. It is off until you review it and turn it on again.", "in the words the person will see");
  Check(status && !status->on && !status->running && status->approved == old_hash && status->changed == new_hash, "it is off, what was approved is kept, and the new content is recorded as changed");
  Check(!w.host->installed[extension_id].enabled && w.host->Count("disable") == 1, "and it was turned off in Chromium");
  Check(w.host->Count("load ") == 0, "the changed content was not loaded");
  Check(w.StagedCopies("alex.hello") == 2, "the new copy is staged, and the old one stays while a registered extension runs from it");
  // Turned on for the content that was shown: the new copy loads.
  std::string refusal;
  Check(!w.TurnOn("alex.hello", old_hash, &refusal), "a click for the old content is refused");
  Check(w.TurnOn("alex.hello", new_hash, &refusal), "a click for the new content turns it on: " + refusal);
  Check(w.host->installed[extension_id].enabled && w.host->installed[extension_id].path == w.engine->StagedPathOf("alex.hello", new_hash), "and it runs from the new copy");
  w.Sync();
  Check(w.StagedCopies("alex.hello") == 1, "the old copy is cleaned up once nothing runs from it");
  const std::optional<config::ModRecord> record = w.engine->RecordOf("alex.hello");
  Check(record.has_value() && record->on && record->approved == new_hash && record->changed.empty(), "and the Profile keeps the new approval");
}

void FolderRemoved() {
  World w;
  w.MakeMod("alex.hello");
  w.MakeMod("alex.stays");
  w.Sync();
  CHECK(w.TurnOn("alex.hello", w.HashOf("alex.hello")));
  CHECK(w.TurnOn("alex.stays", w.HashOf("alex.stays")));
  const std::string extension_id = config::ModExtensionId("alex.hello");
  w.host->Forget();
  CHECK(base::DeletePathRecursively(w.ModFolder("alex.hello")));
  w.Sync();
  Check(w.host->installed.count(extension_id) == 0 && w.host->Count("uninstall " + extension_id) == 1, "a removed folder unloads the mod and removes it from Chromium");
  Check(!base::PathExists(w.Staging().AppendASCII("alex.hello")), "and its staged copies are removed");
  Check(!w.engine->RecordOf("alex.hello").has_value() && w.engine->StatusOf("alex.hello") == nullptr, "and the Profile keeps nothing of it");
  Check(w.host->installed[config::ModExtensionId("alex.stays")].enabled && base::PathExists(w.Staging().AppendASCII("alex.stays")), "another mod is not touched");
  // mods/ itself removed: every mod is gone, which is known (the config folder is there).
  CHECK(base::DeletePathRecursively(w.config_folder.AppendASCII("mods")));
  w.Sync();
  Check(w.host->installed.count(config::ModExtensionId("alex.stays")) == 0 && !base::PathExists(w.Staging().AppendASCII("alex.stays")), "a removed mods/ folder removes them all");
}

void UnknownIsNotGone() {
  World w;
  w.MakeMod("alex.hello");
  w.Sync();
  CHECK(w.TurnOn("alex.hello", w.HashOf("alex.hello")));
  w.host->Forget();
  // The config folder is not there (an unmounted volume, a dotfile manager between two links): nothing is known, so nothing is taken to be gone.
  const base::FilePath moved = w.root.AppendASCII("config-away");
  CHECK(base::Move(w.config_folder, moved));
  w.Sync();
  Check(w.host->log.empty() && w.host->installed[config::ModExtensionId("alex.hello")].enabled && !w.engine->scan_problem().empty(), "a config folder that is not there removes nothing and turns nothing off");
  std::string unreadable;
  Check(!w.TurnOn("alex.hello", w.HashOf("alex.hello"), &unreadable) && !unreadable.empty(), "and nothing can be turned on from what was read before: " + unreadable);
  Check(w.engine->RecordOf("alex.hello").has_value() && w.engine->RecordOf("alex.hello")->on, "and the record stays");
  CHECK(base::Move(moved, w.config_folder));
  w.Sync();
  Check(w.host->log.empty() && w.engine->scan_problem().empty(), "and it is read again when the folder comes back");
#if BUILDFLAG(IS_POSIX)
  // A mod folder that cannot be read: nothing is known of its content, so it is not turned off and not removed.
  if (geteuid() != 0) {
    chmod(w.ModFolder("alex.hello").value().c_str(), 0);
    w.Sync();
    const ModStatus* status = w.engine->StatusOf("alex.hello");
    Check(w.host->log.empty() && w.host->installed[config::ModExtensionId("alex.hello")].enabled, "a folder that cannot be read changes nothing");
    Check(status && status->on && status->state == config::ModState::kCannotLoad, "and says so");
    chmod(w.ModFolder("alex.hello").value().c_str(), 0755);
    w.Sync();
    Check(w.engine->StatusOf("alex.hello") && w.engine->StatusOf("alex.hello")->state == config::ModState::kOn, "it is on again once it can be read");
  }
#endif
}

void IncompleteFolder() {
  World w;
  w.MakeMod("alex.hello");
  w.Sync();
  CHECK(w.TurnOn("alex.hello", w.HashOf("alex.hello")));
  w.host->Forget();
  // More folders than a Profile reads: alex.hello sorts after the first 64, so it is not looked at. Not looked at is not gone.
  for (int i = 0; i < 70; ++i) CHECK(base::CreateDirectory(w.ModFolder("a." + base::NumberToString(1000 + i))));
  w.Sync();
  Check(w.host->log.empty() && w.host->installed[config::ModExtensionId("alex.hello")].enabled, "a mod that mods/ was too big to look at is not taken to be gone, and is not touched");
  Check(w.engine->RecordOf("alex.hello") && w.engine->RecordOf("alex.hello")->on && base::PathExists(w.Staging().AppendASCII("alex.hello")), "its record and its copy stay");
  // It is a mod that is on, so it is read by name even though the listing was cut: a change to it is found, and its removal is known.
  CHECK(Write(w.ModFolder("alex.hello").AppendASCII("panel.html"), "<html><title>Hello</title>changed among many folders</html>"));
  w.Sync();
  const ModStatus* status = w.engine->StatusOf("alex.hello");
  Check(status && status->state == config::ModState::kChanged && !status->running && !w.host->installed[config::ModExtensionId("alex.hello")].enabled,
        "a change to a mod that is on is found even when mods/ was too big to list, and turns it off");
  CHECK(base::DeletePathRecursively(w.ModFolder("alex.hello")));
  w.Sync();
  Check(w.host->installed.count(config::ModExtensionId("alex.hello")) == 0 && !w.engine->RecordOf("alex.hello").has_value() && !w.engine->IsInstalledByEngine(config::ModExtensionId("alex.hello")),
        "and its removal is found: it is removed from Chromium and its record is gone (its copies wait for a read of the whole of mods/)");
}

// ---- Refusals ----

void Refusals() {
  World w;
  w.MakeMod("alex.link");
  w.MakeMod("alex.hard");
  w.MakeMod("alex.fine");
#if BUILDFLAG(IS_POSIX)
  CHECK(symlink("/etc/hosts", w.ModFolder("alex.link").AppendASCII("hosts-link").value().c_str()) == 0);
  CHECK(Write(w.root.AppendASCII("outside.txt"), "x"));
  CHECK(::link(w.root.AppendASCII("outside.txt").value().c_str(), w.ModFolder("alex.hard").AppendASCII("hard.txt").value().c_str()) == 0);
#endif
  // A folder whose name is not the mod's id, and one under crescent.
  CHECK(base::CopyDirectory(w.ModFolder("alex.fine"), w.ModFolder("alex.renamed"), true));
  CHECK(base::CopyDirectory(w.ModFolder("alex.fine"), w.ModFolder("crescent.mine"), true));
  w.Sync();
  const ModStatus* link = w.engine->StatusOf("alex.link");
  Check(link && link->state == config::ModState::kCannotLoad && !w.engine->StatusOf("alex.link")->running && w.StagedCopies("alex.link") == 0, "a symbolic link in a mod refuses it, and nothing is staged");
  const ModStatus* hard = w.engine->StatusOf("alex.hard");
  Check(hard && hard->state == config::ModState::kCannotLoad && w.StagedCopies("alex.hard") == 0, "a hard link in a mod refuses it, and nothing is staged");
  const ModStatus* renamed = w.engine->StatusOf("alex.renamed");
  Check(renamed && renamed->state == config::ModState::kCannotLoad && w.StagedCopies("alex.renamed") == 0, "a folder whose name is not the mod's id is refused");
  Check(w.engine->StatusOf("crescent.mine") == nullptr && !base::PathExists(w.Staging().AppendASCII("crescent.mine")), "an id under crescent. is not read at all");
  Check(w.engine->StatusOf("alex.fine") && w.engine->StatusOf("alex.fine")->state == config::ModState::kOff, "a good mod beside them is fine");
  std::string refusal;
  Check(!w.TurnOn("alex.link", "0", &refusal) && !w.TurnOn("alex.hard", "0", &refusal) && !w.TurnOn("alex.renamed", "0", &refusal), "none of them can be turned on");
  Check(w.host->log.empty(), "and none was loaded");
  // A mod that is on and then gets a link is turned off, and the link is not followed.
  CHECK(w.TurnOn("alex.fine", w.HashOf("alex.fine")));
#if BUILDFLAG(IS_POSIX)
  CHECK(symlink("/etc/hosts", w.ModFolder("alex.fine").AppendASCII("later-link").value().c_str()) == 0);
#endif
  w.Sync();
  const ModStatus* fine = w.engine->StatusOf("alex.fine");
  Check(fine && fine->state == config::ModState::kCannotLoad && !fine->running && !w.host->installed[config::ModExtensionId("alex.fine")].enabled, "a link put into a mod that was on turns it off");
  Check(w.engine->RecordOf("alex.fine") && !w.engine->RecordOf("alex.fine")->on, "and the person's turn-on is not kept");
}

// ---- Profiles that never load ----

void NeverLoads() {
  {
    // A Private or Guest Profile: a record that says on loads nothing.
    World w(/*regular=*/false);
    w.MakeMod("alex.hello");
    base::DictValue entry;
    entry.Set("on", true);
    entry.Set("approved", std::string(64, 'a'));
    ScopedDictPrefUpdate(&w.prefs, crescent::kModsPref)->Set("alex.hello", std::move(entry));
    w.Sync();
    std::string refusal;
    Check(w.host->Count("load ") == 0 && w.host->installed.empty(), "a Private or Guest Profile never loads a mod");
    Check(!w.TurnOn("alex.hello", w.HashOf("alex.hello"), &refusal) && w.host->Count("load ") == 0, "and cannot be told to: " + refusal);
  }
  {
    // Safe mode: a mod Chromium loaded from its memory of last time is turned off, and none loads.
    World w;
    w.MakeMod("alex.hello");
    w.Sync();
    const std::string hash = w.HashOf("alex.hello");
    CHECK(w.TurnOn("alex.hello", hash));
    w.host->Forget();
    w.Restart(/*regular=*/true, /*safe_mode=*/true);
    w.engine->UnloadAll();
    w.Sync();
    const std::string extension_id = config::ModExtensionId("alex.hello");
    Check(!w.host->installed[extension_id].enabled && w.host->Count("load ") == 0, "safe mode turns off what Chromium remembered, and loads none");
    const ModStatus* status = w.engine->StatusOf("alex.hello");
    Check(status && status->state == config::ModState::kHeldBack && status->on && !status->running, "and the mod is on, held back");
    w.Restart();
    w.Sync();
    Check(w.host->installed[extension_id].enabled && w.engine->StatusOf("alex.hello")->state == config::ModState::kOn, "the next normal start runs it again: the person's choice was kept");
  }
  {
    // Safe mode reads no config folder, so there is no scan to turn anything off: what Chromium remembered is turned off at the start, before and without one.
    World w;
    w.MakeMod("alex.hello");
    w.Sync();
    CHECK(w.TurnOn("alex.hello", w.HashOf("alex.hello")));
    CHECK(base::Move(w.config_folder, w.root.AppendASCII("config-away")));
    w.Restart(/*regular=*/true, /*safe_mode=*/true);
    w.engine->UnloadAll();
    Check(!w.host->installed[config::ModExtensionId("alex.hello")].enabled, "safe mode turns off what Chromium remembered even when mods/ cannot be read");
  }
}

// ---- The registry ----

void Registry() {
  World w;
  w.MakeMod("alex.hello");
  w.Sync();
  const std::string hash = w.HashOf("alex.hello");
  const std::string extension_id = config::ModExtensionId("alex.hello");
  // Something registers the staged copy of a mod that was never turned on in Crescent, and tells the registry: Chromium refuses it (no record answers the question), and the
  // engine does not turn it on.
  w.host->installed[extension_id] = FakeHost::Entry{false, w.engine->StagedPathOf("alex.hello", hash)};
  w.engine->OnExtensionEvent(config::OutsideEvent::kLoaded, extension_id, w.host->installed[extension_id].path);
  Check(!w.host->installed[extension_id].enabled && w.host->Count("enable ") == 0, "a registration of a staged copy that nobody turned on is not active, and the engine does not enable it");
  w.Sync();
  Check(!w.host->installed[extension_id].enabled, "and stays off");
  Check(w.engine->RecordOf("alex.hello") == std::nullopt, "and nothing is kept of that");
  Check(!w.engine->IsInstalledByEngine(extension_id) && w.host->Count("uninstall ") == 0 && w.host->Count("disable ") == 0, "and, not being Crescent's, it is not disabled or removed either");
  w.host->installed.erase(extension_id);
  // Turned on properly; then the person turns it off in the extensions page: that is kept as off.
  CHECK(w.TurnOn("alex.hello", hash));
  w.host->Forget();
  w.host->PersonDisables(extension_id);
  Check(w.engine->RecordOf("alex.hello") && !w.engine->RecordOf("alex.hello")->on && w.engine->RecordOf("alex.hello")->approved == hash, "turning a mod off in the extensions page is kept: off, with what was approved");
  w.Sync();
  Check(!w.host->installed[extension_id].enabled && w.host->Count("load ") == 0, "and the service does not turn it back on");
  // Turning it on there: Chromium refuses, since no record answers its question; Crescent's own click is the way on.
  w.host->PersonEnables(extension_id);
  Check(!w.host->installed[extension_id].enabled, "turning it on in the extensions page, without Crescent's click, is refused by Chromium");
  w.host->PersonReloads(extension_id);
  Check(!w.host->installed[extension_id].enabled, "and so is reloading it there");
  // Turn on again properly, and the person removes it in the extensions page.
  CHECK(w.TurnOn("alex.hello", hash));
  w.host->PersonUninstalls(extension_id);
  Check(w.engine->RecordOf("alex.hello") && !w.engine->RecordOf("alex.hello")->on, "removing it in the extensions page turns it off in Crescent's record");
  w.Sync();
  Check(w.host->installed.count(extension_id) == 0 || !w.host->installed[extension_id].enabled, "and it is not put back by itself");
  CHECK(w.TurnOn("alex.hello", hash));
  Check(w.host->installed[extension_id].enabled && w.host->installed[extension_id].path == w.engine->StagedPathOf("alex.hello", hash), "turned on in Crescent it loads again from the staged copy");
  // A mod that is reloaded by something other than the service, from a copy that was changed: found, and turned off.
  const base::FilePath staged = w.engine->StagedPathOf("alex.hello", hash);
#if BUILDFLAG(IS_POSIX)
  ChangeStagedFile(staged.AppendASCII("panel.html"), "<html>changed after it was staged</html>");
#endif
  w.host->ReloadFromDisk(extension_id);
  CHECK(WaitUntil([&] { return !w.engine->Busy() && !w.host->installed[extension_id].enabled; }));
  const ModStatus* status = w.engine->StatusOf("alex.hello");
  Check(status && !status->running && w.engine->RecordOf("alex.hello") && !w.engine->RecordOf("alex.hello")->on, "a copy changed under a mod that Chromium reloads turns the mod off");
  w.Sync();
  Check(base::PathExists(staged.AppendASCII("panel.html")) && ReadText(staged.AppendASCII("panel.html")).find("changed after") == std::string::npos, "and the copy is made again from what was read");
  // Events of extensions that are not mods are not the service's business.
  w.host->Forget();
  w.engine->OnExtensionEvent(config::OutsideEvent::kDisabled, "abcdefghijklmnopabcdefghijklmnop", w.root);
  Check(w.host->log.empty(), "an extension that is not a mod is not touched");
}

// ---- A load that fails ----

void LoadFails() {
  World w;
  w.MakeMod("alex.hello");
  w.Sync();
  const std::string hash = w.HashOf("alex.hello");
  w.host->fail_loads = true;
  CHECK(w.TurnOn("alex.hello", hash));
  const ModStatus* status = w.engine->StatusOf("alex.hello");
  Check(status && !status->running && status->state == config::ModState::kCannotLoad && status->on, "a load that fails is reported, and the person's choice is kept");
  Check(w.host->Count("load ") == 1, "and not tried over and over");
  w.Sync();
  Check(w.host->Count("load ") == 1, "not even by the next read");
  w.host->fail_loads = false;
  CHECK(w.TurnOn("alex.hello", hash));
  Check(w.host->Count("load ") == 2 && w.engine->StatusOf("alex.hello")->running, "turning it on again tries again");
}

// ---- What the config service sees of mods/ ----

void FolderStamp() {
  World w;
  const base::FilePath mods = w.config_folder.AppendASCII("mods");
  Check(crescent::ModsFolderStamp(mods).empty(), "no mods/: an empty stamp");
  w.MakeMod("alex.hello");
  const std::string first = crescent::ModsFolderStamp(mods);
  Check(!first.empty() && crescent::ModsFolderStamp(mods) == first, "the same folder, the same stamp");
  CHECK(Write(w.ModFolder("alex.hello").AppendASCII("panel.html"), "<html>another</html>"));
  const std::string second = crescent::ModsFolderStamp(mods);
  Check(second != first, "a file edited gives another");
  CHECK(Write(w.ModFolder("alex.hello").AppendASCII("new.js"), "1"));
  const std::string third = crescent::ModsFolderStamp(mods);
  Check(third != second, "a file added gives another");
  CHECK(base::DeleteFile(w.ModFolder("alex.hello").AppendASCII("new.js")));
  CHECK(Write(w.ModFolder("alex.hello").AppendASCII("panel.html"), "<html>another</html>"));
  Check(crescent::ModsFolderStamp(mods) != third, "a file removed gives another");
#if BUILDFLAG(IS_POSIX)
  // A same-size edit that leaves the mtime within the same second, and a file written in place, are told apart by the nanoseconds, the inode and the change time.
  const base::FilePath panel = w.ModFolder("alex.hello").AppendASCII("panel.html");
  const std::string before = crescent::ModsFolderStamp(mods);
  const base::Time base_time = base::Time::FromSecondsSinceUnixEpoch(1700000000);
  CHECK(base::TouchFile(panel, base_time, base_time));
  const std::string at_zero = crescent::ModsFolderStamp(mods);
  CHECK(base::TouchFile(panel, base_time, base_time + base::Nanoseconds(1000)));
  Check(before != at_zero && crescent::ModsFolderStamp(mods) != at_zero, "a change of the modified time by less than a second changes the stamp");
  const std::string own = crescent::ModsFolderStamp(mods);
  CHECK(base::WriteFile(w.root.AppendASCII("replacement.html"), ReadText(panel)));
  CHECK(base::TouchFile(w.root.AppendASCII("replacement.html"), base_time, base_time + base::Nanoseconds(1000)));
  CHECK(base::Move(w.root.AppendASCII("replacement.html"), panel));
  Check(crescent::ModsFolderStamp(mods) != own, "a file replaced by another of the same size and time changes it (its inode and change time are in it)");
  // A tree with more entries than the stamp reads is cut while it is walked, and says so.
  for (int i = 0; i < 40; ++i) CHECK(Write(w.ModFolder("alex.hello").AppendASCII("many").AppendASCII("f" + base::NumberToString(i)), "x"));
  Check(!crescent::ModsFolderStamp(mods).empty(), "a tree with many files still gets a stamp");
  Check(!crescent::ModsFolderStampIsPartial(crescent::ModsFolderStamp(mods)), "and a stamp of a folder that was looked at whole is not partial");
  // A folder deeper than the walk goes is not looked at whole: its stamp says so, and an edit below the cut leaves the stamp as it was (which is why the caller must not trust it).
  base::FilePath deep = w.ModFolder("alex.hello").AppendASCII("deep");
  for (int i = 0; i < 45; ++i) deep = deep.AppendASCII("d");
  CHECK(Write(deep.AppendASCII("file.txt"), "one"));
  const std::string deep_stamp = crescent::ModsFolderStamp(mods);
  Check(crescent::ModsFolderStampIsPartial(deep_stamp), "a mods/ that is deeper than the walk goes has a partial stamp");
  CHECK(Write(deep.AppendASCII("file.txt"), "two!"));
  Check(crescent::ModsFolderStamp(mods) == deep_stamp && crescent::ModsFolderStampIsPartial(crescent::ModsFolderStamp(mods)), "an edit below the cut does not change it, and it stays partial: the caller looks at its mods by name");
  Check(!crescent::ModsFolderStampIsPartial(std::string()) && !crescent::ModsFolderStampIsPartial("link"), "an absent mods/ and a link are not partial");
#endif
  CHECK(base::DeletePathRecursively(mods));
  Check(crescent::ModsFolderStamp(mods).empty(), "mods/ removed: an empty stamp again");
}

}  // namespace

int main(int argc, char** argv) {
  base::AtExitManager exit_manager;
  base::CommandLine::Init(argc, argv);
  TestTimeouts::Initialize();
  base::test::TaskEnvironment task_environment;
  KeyTest();
  OffByDefault();
  TurnOnLoads();
  HistoryGrants();
  StagingIsClosed();
  ReloadAndEnableRefused();
  CopyIsReadBackBeforeTheRecord();
  Generations();
  AfterTheLoad();
  InstalledIds();
  Ownership();
  EditKeepingTheHash();
  HashChange();
  FolderRemoved();
  UnknownIsNotGone();
  IncompleteFolder();
  Refusals();
  NeverLoads();
  Registry();
  LoadFails();
  FolderStamp();
  printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
