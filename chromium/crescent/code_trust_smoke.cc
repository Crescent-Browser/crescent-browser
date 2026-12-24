// Copyright 2026 Crescent Authors. MIT License.
// The code trust path in the browser (v0.2 step 9, docs/plans/v0.2/themes-boosts-mods.md B5), against real files, Chromium's real SQLite and a real sealed store with the
// test Encryptor, in temporary folders:
//   * quarantine: <data folder>/Crescent Sync/incoming/<kind>.<id>/<hash>/ with <hash>.origin.json beside it, files 0600 and folders 0700 and nothing executable (a script's
//     exec bit is in the manifest beside it, not on the file), at most five versions of an item and the approved one never removed, hooks refused, nothing appears in the config folder;
//   * the trust store: the approval is in <data folder>/Crescent Sync/code-trust, sealed at rest, read back as written; a record that cannot be opened is an error and never
//     "not approved", and stops a put in quarantine and an approval before they change anything; another key opens nothing;
//   * an approval copies exactly the hashed files into the config folder (mods/<id>, superboosts/<id>, scripts/<id>), 0644 or 0755 where the manifest says exec, and keeps what
//     was there in config-backups/; a moved-from click approves nothing; "Not now" (reading and describing, and not approving) changes no byte anywhere;
//   * an approved mod is still off: the real mods engine lists it off, with no record, and calls the extension system for nothing; a mod that was on and is approved in a new
//     version is "changed", off, and loads nothing;
//   * an approved item that is edited by hand is local from then on (StateOf); an item with no approval is "not approved";
//   * nothing that reads the config folder reads quarantine: the mods engine, the staging folder and the config service never meet a mod planted in incoming/;
//   * a store that fails closed: an Encryptor that cannot seal approves nothing and installs nothing; a linked or hard-linked store file, a linked or file-shaped `Crescent Sync` and a
//     folder that cannot be looked at, and a user data folder that is a link, are errors and never "absent"; a sealed record of the approval under way is written before anything in the
//     config folder changes and recovery acts on it alone (the old copy back, or the files recorded, or nothing and the paths named); a folder with a name like a leftover and no
//     record is a person's own;
//   * a copy approved over an enabled mod starts off: HoldOff clears the on-record in every engine before the files are published, an engine made while it lasts starts with
//     the mod off, and the mod cannot be turned on until the hold is released.
// What a smoke cannot reach (the dialog, a click, the scroll to the end, the half second of guard, a real Keychain, the settings card) is in the live checks
// (docs/implementation-status.md). Nothing of the person's is read.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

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
#include "base/functional/callback_helpers.h"
#include "base/run_loop.h"
#include "base/task/single_thread_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/test/bind.h"
#include "base/test/task_environment.h"
#include "base/test/test_timeouts.h"
#include "base/time/time.h"
#include "base/values.h"
#include "components/os_crypt/async/browser/test_utils.h"
#include "components/os_crypt/async/common/encryptor.h"
#include "components/prefs/scoped_user_pref_update.h"
#include "components/prefs/testing_pref_service.h"
#include "crescent/code_trust.h"
#include "crescent/keychain_test_encryptors.h"
#include "crescent/config_history.h"
#include "crescent/config_service.h"
#include "crescent/mods_engine.h"
#include "crescent/sync_sqlite_store.h"
#include <native/core/config/mod_manifest.h>
#include <native/core/config/mods_state.h>

namespace {

namespace config = crescent::config;
using crescent::ApprovalClick;
using crescent::CodeTrust;
using crescent::CodeTrustTestAccess;
using crescent::ModsEngine;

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

bool Write(const base::FilePath& path, const std::string& text, int mode = 0644) {
  if (!base::CreateDirectory(path.DirName()) || !base::WriteFile(path, text)) return false;
  return base::SetPosixFilePermissions(path, mode);
}
std::string ReadText(const base::FilePath& path) {
  std::string text;
  base::ReadFileToString(path, &text);
  return text;
}
int ModeOf(const base::FilePath& path) {
  int mode = -1;
  base::GetPosixFilePermissions(path, &mode);
  return mode;
}

// Every file and folder below `root`: its relative name, and its bytes and mode (a file) or "dir" and mode (a folder). Two equal snapshots are two equal trees.
std::map<std::string, std::string> Snapshot(const base::FilePath& root) {
  std::map<std::string, std::string> tree;
  base::FileEnumerator all(root, true, base::FileEnumerator::FILES | base::FileEnumerator::DIRECTORIES | base::FileEnumerator::SHOW_SYM_LINKS);
  for (base::FilePath item = all.Next(); !item.empty(); item = all.Next()) {
    base::FilePath relative;
    root.AppendRelativePath(item, &relative);
    tree[relative.AsUTF8Unsafe()] = (base::DirectoryExists(item) ? std::string("dir ") : ReadText(item) + " ") + std::to_string(ModeOf(item));
  }
  return tree;
}
// The files only, by relative name.
std::set<std::string> FilesUnder(const base::FilePath& root) {
  std::set<std::string> files;
  base::FileEnumerator all(root, true, base::FileEnumerator::FILES);
  for (base::FilePath item = all.Next(); !item.empty(); item = all.Next()) {
    base::FilePath relative;
    root.AppendRelativePath(item, &relative);
    files.insert(relative.AsUTF8Unsafe());
  }
  return files;
}

// A stand-in for Chromium's extension system that only counts what the engine asks of it.
class CountingHost : public crescent::ModsHost {
 public:
  Installed Find(const std::string&) override { return Installed(); }
  void Load(const base::FilePath&, LoadDone done) override {
    ++loads;
    std::move(done).Run(std::string(), "not in this smoke");
  }
  void Enable(const std::string&) override { ++enables; }
  void Disable(const std::string&) override {}
  void Uninstall(const std::string&) override {}
  int loads = 0;
  int enables = 0;
};

struct World {
  explicit World(scoped_refptr<const os_crypt_async::Encryptor> key = nullptr) {
    CHECK(temp.CreateUniqueTempDir());
    root = base::MakeAbsoluteFilePath(temp.GetPath());
    data = root.AppendASCII("data");
    config_folder = root.AppendASCII("config");
    source = root.AppendASCII("source");
    CHECK(base::CreateDirectory(data));
    CHECK(base::CreateDirectory(config_folder));
    CHECK(base::CreateDirectory(source));
    encryptor = key ? key : scoped_refptr<const os_crypt_async::Encryptor>(os_crypt_async::GetTestEncryptorForTesting());
    trust = std::make_unique<CodeTrust>(data, config_folder, encryptor);
  }
  // The mod's folder in `source/<name>`, from the core's own skeleton, with `extra` files on top.
  base::FilePath MakeMod(const std::string& name, const std::string& id, const std::map<std::string, std::string>& extra = {}) {
    const base::FilePath folder = source.AppendASCII(name);
    for (const config::ModSkeletonFile& file : config::ModSkeleton(id, config::ModKind::kPanel)) CHECK(Write(folder.AppendASCII(file.path), file.text));
    for (const auto& [path, text] : extra) CHECK(Write(folder.AppendASCII(path), text));
    return folder;
  }
  base::FilePath Incoming() const { return data.AppendASCII("Crescent Sync").AppendASCII("incoming"); }
  base::FilePath StorePath() const { return data.AppendASCII("Crescent Sync").AppendASCII("code-trust"); }
  base::Time At(int64_t seconds) const { return base::Time::FromSecondsSinceUnixEpoch(1700000000 + seconds); }
  config::QuarantinePut Put(config::CodeKind kind, const std::string& id, const base::FilePath& from, int64_t seconds = 0) {
    return trust->PutFolder(kind, id, from.AsUTF8Unsafe(), At(seconds));
  }
  // The origin the prompt would show now.
  config::CodeOrigin Shown(config::CodeKind kind, const std::string& id, const std::string& hash) { return trust->Describe(kind, id, hash).origin; }
  config::ApprovalOutcome Approve(config::CodeKind kind, const std::string& id, const std::string& hash, int64_t seconds = 100) {
    return trust->Approve(CodeTrustTestAccess::Click(), kind, id, hash, Shown(kind, id, hash), At(seconds));
  }
  base::FilePath ModDestination(const std::string& id) const { return config_folder.AppendASCII("mods").AppendASCII(id); }

  base::ScopedTempDir temp;
  base::FilePath root, data, config_folder, source;
  scoped_refptr<const os_crypt_async::Encryptor> encryptor;
  std::unique_ptr<CodeTrust> trust;
};

// ---- Quarantine ----

void QuarantinePaths() {
  World w;
  const base::FilePath src = w.MakeMod("pomodoro", "alex.pomodoro", {{"sub/deep.js", "// deep\n"}});
  const std::map<std::string, std::string> config_before = Snapshot(w.config_folder);
  const config::QuarantinePut put = w.Put(config::CodeKind::kMod, "alex.pomodoro", src);
  Check(put.ok && config::IsQuarantineHash(put.hash), "a mod is put in quarantine");
  const base::FilePath version = w.Incoming().AppendASCII("mod.alex.pomodoro").AppendASCII(put.hash);
  Check(base::DirectoryExists(version) && base::PathExists(version.AppendASCII("manifest.json")), "at incoming/<kind>.<id>/<hash>/, with its files");
  Check(base::PathExists(w.Incoming().AppendASCII("mod.alex.pomodoro").AppendASCII(put.hash + ".origin.json")), "and origin.json beside it");
  bool modes_ok = true;
  base::FileEnumerator all(version, true, base::FileEnumerator::FILES | base::FileEnumerator::DIRECTORIES);
  for (base::FilePath item = all.Next(); !item.empty(); item = all.Next()) {
    const int mode = ModeOf(item);
    modes_ok = modes_ok && (base::DirectoryExists(item) ? mode == 0700 : mode == 0600);
  }
  Check(modes_ok && ModeOf(version) == 0700, "files are 0600 and folders 0700");
  Check(!(ModeOf(base::MakeAbsoluteFilePath(w.data.AppendASCII("Crescent Sync"))) & 077), "the Crescent Sync folder is the person's only");
  Check(Snapshot(w.config_folder) == config_before, "nothing appeared in the config folder");
  Check(!base::PathExists(w.config_folder.AppendASCII("mods")), "no mods/ folder was made there");
  Check(!w.data.IsParent(w.config_folder) && !w.config_folder.IsParent(w.data), "and quarantine is not inside the config folder (nor it inside quarantine)");

  const config::QuarantinePut again = w.Put(config::CodeKind::kMod, "alex.pomodoro", src, 10);
  Check(again.ok && again.already_there && again.hash == put.hash, "the same version again is already there");

  // A script keeps its exec bit in the manifest beside it, never on the file.
  const base::FilePath script = w.source.AppendASCII("ci-status");
  CHECK(Write(script, "#!/bin/sh\necho ok\n", 0755));
  const config::QuarantinePut script_put = w.Put(config::CodeKind::kScript, "ci-status", script);
  Check(script_put.ok, "a script is put in quarantine");
  const base::FilePath script_file = w.Incoming().AppendASCII("script.ci-status").AppendASCII(script_put.hash).AppendASCII("ci-status");
  Check(base::PathExists(script_file) && ModeOf(script_file) == 0600, "its file is 0600, not executable");
  Check(ReadText(w.Incoming().AppendASCII("script.ci-status").AppendASCII(script_put.hash + ".manifest.json")).find("\"exec\":true") != std::string::npos, "and the manifest says it may be run");

  // A hook is not taken from elsewhere.
  const base::FilePath hook = w.source.AppendASCII("post-update");
  CHECK(Write(hook, "#!/bin/sh\n", 0755));
  const config::QuarantinePut hook_put = w.Put(config::CodeKind::kHook, "post-update", hook);
  Check(!hook_put.ok && !hook_put.problems.empty() && !base::PathExists(w.Incoming().AppendASCII("hook.post-update")), "a hook is refused, and nothing is made for it");
  // And a mod that takes the place of one that ships with Crescent.
  const base::FilePath shipped = w.MakeMod("shipped", "alex.panel");
  const config::QuarantinePut named = w.Put(config::CodeKind::kMod, "crescent.panel", shipped);
  Check(!named.ok && !base::PathExists(w.Incoming().AppendASCII("mod.crescent.panel")), "a mod that claims the id of one of Crescent's own is refused");
}

void VersionsKeptAndApproved() {
  World w;
  std::vector<std::string> hashes;
  for (int i = 0; i < 7; ++i) {
    const base::FilePath src = w.MakeMod("v" + std::to_string(i), "alex.pomodoro", {{"notes.txt", "version " + std::to_string(i) + "\n"}});
    const config::QuarantinePut put = w.Put(config::CodeKind::kMod, "alex.pomodoro", src, i);
    Check(put.ok, "version " + std::to_string(i) + " is put");
    hashes.push_back(put.hash);
    if (i == 0) Check(w.Approve(config::CodeKind::kMod, "alex.pomodoro", put.hash).ok, "the first version is approved");
  }
  const config::QuarantineListing listing = config::ListQuarantine(w.data.AsUTF8Unsafe());
  size_t count = 0;
  bool has_first = false, has_last = false;
  for (const config::QuarantinedVersion& version : listing.versions) {
    ++count;
    has_first = has_first || version.hash == hashes.front();
    has_last = has_last || version.hash == hashes.back();
  }
  Check(listing.whole && count <= config::kMaxQuarantineVersions, "at most five versions of an item stay");
  Check(has_first, "the approved version is never the one that goes");
  Check(has_last, "and the newest stays");
  const config::WaitingVersions waiting = w.trust->Waiting();
  bool lists_approved = false;
  for (const config::QuarantinedVersion& version : waiting.versions) lists_approved = lists_approved || version.hash == hashes.front();
  Check(waiting.whole && !lists_approved && waiting.versions.size() == count - 1, "what waits is every version but the approved one");

  // What comes in a shared file has to be the files that were looked at, and pushes none of them out.
  const std::map<std::string, std::string> before = Snapshot(w.Incoming());
  const auto put_shared = [&](const std::string& id, const base::FilePath& from, const std::string& hash) {
    return w.trust->PutFromSharedFile(config::CodeKind::kMod, id, from.AsUTF8Unsafe(), "work.crescent-bundle", hash, w.At(50));
  };
  const base::FilePath shared = w.MakeMod("shared", "alex.pomodoro", {{"notes.txt", "shared\n"}});
  const config::QuarantinePut others = put_shared("alex.pomodoro", shared, hashes.back());
  Check(!others.ok && config::IsQuarantineHash(others.hash) && others.hash != hashes.back(), "a shared file's mod with other files than were looked at is refused");
  Check(!put_shared("alex.pomodoro", shared, std::string()).ok, "and one of which nobody says what they have to be");
  Check(!put_shared("alex.pomodoro", shared, others.hash).ok, "and a sixth version");
  Check(Snapshot(w.Incoming()) == before, "none of them changes anything");
  const base::FilePath friends = w.MakeMod("friends", "alex.friends");
  const std::string friends_hash = put_shared("alex.friends", friends, hashes.back()).hash;
  const config::QuarantinePut added = put_shared("alex.friends", friends, friends_hash);
  Check(added.ok && !added.evicted, "with room and the right files it waits");
  const config::CodeOrigin origin = w.Shown(config::CodeKind::kMod, "alex.friends", added.hash);
  Check(origin.from == config::OriginFrom::kBundle && origin.file == "work.crescent-bundle", "and says which file it came in");
}

// ---- The trust store ----

void SealedStore() {
  World w;
  const base::FilePath src = w.MakeMod("pomodoro", "alex.pomodoro");
  const config::QuarantinePut put = w.Put(config::CodeKind::kMod, "alex.pomodoro", src);
  Check(w.trust->store().Get(config::CodeKind::kMod, "alex.pomodoro").kind == crescent::TrustLookup::Kind::kAbsent, "before any approval the store says absent");
  Check(w.trust->StateOf(config::CodeKind::kMod, "alex.pomodoro") == CodeTrust::State::kNotApproved, "and the item is not approved");
  const config::ApprovalOutcome outcome = w.Approve(config::CodeKind::kMod, "alex.pomodoro", put.hash);
  Check(outcome.ok, "approving writes the approval down");
  Check(base::PathExists(w.StorePath()) && ModeOf(w.StorePath()) == 0600, "in Crescent Sync/code-trust, owner only");
  const crescent::TrustLookup got = w.trust->store().Get(config::CodeKind::kMod, "alex.pomodoro");
  Check(got.kind == crescent::TrustLookup::Kind::kPresent && got.record.hash == put.hash && got.record.n == 1 && got.record.approved_at == 1700000100 &&
            got.record.origin.from == config::OriginFrom::kFolder && got.record.author.empty(),
        "it reads back as written: hash, counter 1, the day, the folder, no author");
  // What is on disk is sealed: the value is the version byte, a nonce, a ciphertext; and the hash is nowhere in the file.
  {
    crescent::SyncSqliteStore raw;
    Check(raw.Open(w.StorePath()), "the file is a database");
    const crescent_store* table = raw.table();
    const std::string key = "mod.alex.pomodoro";
    crescent_buffer out = {};
    const int rv = table->get(table->user, crescent::kCodeTrustSpace, reinterpret_cast<const uint8_t*>(key.data()), key.size(), &out);
    std::string stored = out.data ? std::string(reinterpret_cast<const char*>(out.data), out.size) : std::string();
    free(out.data);
    Check(rv == 0 && !stored.empty() && static_cast<uint8_t>(stored[0]) == 0x02 && stored.find(put.hash) == std::string::npos && stored.find("folder") == std::string::npos,
          "the stored value is sealed: it holds neither the hash nor the words of the record");
    raw.Close();
  }
  Check(ReadText(w.StorePath()).find(put.hash) == std::string::npos, "the hash is not in the file");
  // Another key opens nothing, and that is an error, not "never approved".
  {
    CodeTrust other(w.data, w.config_folder, os_crypt_async::GetTestEncryptorForTesting());
    Check(other.store().Get(config::CodeKind::kMod, "alex.pomodoro").kind == crescent::TrustLookup::Kind::kError, "another key cannot open the approval, and says so");
    Check(other.StateOf(config::CodeKind::kMod, "alex.pomodoro") == CodeTrust::State::kUnknown, "the item's state is unknown then");
  }
  // A value changed on disk is refused the same way.
  {
    crescent::SyncSqliteStore raw;
    CHECK(raw.Open(w.StorePath()));
    const crescent_store* table = raw.table();
    const std::string key = "mod.alex.pomodoro";
    const std::string junk = std::string("\x02", 1) + std::string(64, 'x');
    CHECK(table->begin(table->user) == 0);
    CHECK(table->put(table->user, crescent::kCodeTrustSpace, reinterpret_cast<const uint8_t*>(key.data()), key.size(), reinterpret_cast<const uint8_t*>(junk.data()), junk.size()) == 0);
    CHECK(table->commit(table->user) == 0);
    raw.Close();
  }
  Check(w.trust->store().Get(config::CodeKind::kMod, "alex.pomodoro").kind == crescent::TrustLookup::Kind::kError, "a changed value is an error");
  // And with the approvals unreadable, nothing is put aside and nothing is approved.
  const base::FilePath second = w.MakeMod("second", "alex.other");
  const std::map<std::string, std::string> before = Snapshot(w.data.AppendASCII("Crescent Sync").AppendASCII("incoming"));
  const config::QuarantinePut refused = w.Put(config::CodeKind::kMod, "alex.other", second, 5);
  Check(!refused.ok && Snapshot(w.data.AppendASCII("Crescent Sync").AppendASCII("incoming")) == before, "a put is refused while the approvals cannot be read, and changes nothing");
  const config::QuarantinePut first_again = w.Put(config::CodeKind::kMod, "alex.pomodoro", src, 6);
  Check(!first_again.ok, "also for an item that is approved");
  const std::map<std::string, std::string> config_before = Snapshot(w.config_folder);
  const config::ApprovalOutcome blocked = w.Approve(config::CodeKind::kMod, "alex.pomodoro", put.hash, 200);
  Check(!blocked.ok && Snapshot(w.config_folder) == config_before, "an approval is refused while the approvals cannot be read, and changes nothing");
}

// ---- What an approval does ----

void ApprovalCopiesExactly() {
  World w;
  const base::FilePath src = w.MakeMod("pomodoro", "alex.pomodoro", {{"sub/deep.js", "// deep\n"}, {".hidden", "x"}});
  const config::QuarantinePut put = w.Put(config::CodeKind::kMod, "alex.pomodoro", src);
  Check(put.ok, "the mod is waiting");
  const config::QuarantineRead read = config::ReadQuarantined(w.data.AsUTF8Unsafe(), config::CodeKind::kMod, "alex.pomodoro", put.hash);
  Check(read.ok, "and reads back");
  // A copy that is not a click is refused and changes nothing.
  {
    ApprovalClick click = CodeTrustTestAccess::Click();
    ApprovalClick taken = std::move(click);
    const std::map<std::string, std::string> before = Snapshot(w.root);
    const config::ApprovalOutcome none = w.trust->Approve(std::move(click), config::CodeKind::kMod, "alex.pomodoro", put.hash, w.Shown(config::CodeKind::kMod, "alex.pomodoro", put.hash), w.At(50));
    Check(!none.ok && Snapshot(w.root) == before && taken.valid() && !click.valid(), "a click that was moved away approves nothing");
  }
  // Not now: describing and listing, which the dialog does, change no byte anywhere.
  {
    const std::map<std::string, std::string> before = Snapshot(w.root);
    const crescent::CodeDescription description = w.trust->Describe(config::CodeKind::kMod, "alex.pomodoro", put.hash);
    const config::WaitingVersions waiting = w.trust->Waiting();
    Check(description.ok && !description.view.title.empty() && !description.view.files.empty() && waiting.versions.size() == 1, "what the dialog shows is read");
    Check(!description.view.files.front().is_change && description.view.version_line.find("First") != std::string::npos, "a first version shows its files whole");
    Check(description.view.after_line.find("switched off") != std::string::npos, "and says a mod is switched off afterwards");
    Check(Snapshot(w.root) == before, "reading it and then not approving (Not now) changes no byte anywhere");
    Check(!base::PathExists(w.ModDestination("alex.pomodoro")) && !base::PathExists(w.StorePath()), "no mod is in the config folder and nothing is recorded");
  }
  // An old copy by hand, which the approval keeps in config-backups/.
  CHECK(Write(w.ModDestination("alex.pomodoro").AppendASCII("extra.txt"), "mine\n"));
  CHECK(Write(w.ModDestination("alex.pomodoro").AppendASCII("manifest.json"), "{}\n"));
  const config::ApprovalOutcome outcome = w.Approve(config::CodeKind::kMod, "alex.pomodoro", put.hash, 100);
  Check(outcome.ok && outcome.replaced, "approving replaces what was there");
  std::set<std::string> hashed;
  for (const config::CodeFile& file : read.value.item.files) hashed.insert(file.path);
  Check(FilesUnder(w.ModDestination("alex.pomodoro")) == hashed, "the config folder holds exactly the hashed files: no hidden file, no extra one");
  bool same = true, modes = true;
  for (const config::ApprovalFileBytes& file : read.value.files) {
    const base::FilePath copy = w.ModDestination("alex.pomodoro").AppendASCII(file.path);
    same = same && ReadText(copy) == file.bytes;
    modes = modes && ModeOf(copy) == 0644;
  }
  Check(same && modes, "with the same bytes, 0644");
  Check(config::ConfigItemHash(w.config_folder.AsUTF8Unsafe(), config::CodeKind::kMod, "alex.pomodoro") == put.hash, "and the hash of what is there is the approved one");
  bool kept = false;
  const base::FilePath backups = w.config_folder.AppendASCII("config-backups").AppendASCII("mods").AppendASCII("alex.pomodoro");
  base::FileEnumerator copies(backups, false, base::FileEnumerator::DIRECTORIES);
  for (base::FilePath copy = copies.Next(); !copy.empty(); copy = copies.Next()) {
    kept = kept || ReadText(copy.AppendASCII("alex.pomodoro").AppendASCII("extra.txt")) == "mine\n";
  }
  Check(kept, "what was there is kept in config-backups/mods/alex.pomodoro/");
  Check(w.trust->StateOf(config::CodeKind::kMod, "alex.pomodoro") == CodeTrust::State::kApproved, "the item is approved");

  // A new version: the dialog shows the change against the approved one, and the approval counts up.
  const base::FilePath next = w.MakeMod("pomodoro2", "alex.pomodoro", {{"sub/deep.js", "// deeper\n"}});
  const config::QuarantinePut put2 = w.Put(config::CodeKind::kMod, "alex.pomodoro", next, 200);
  Check(put2.ok && put2.hash != put.hash, "a second version waits");
  const crescent::CodeDescription change = w.trust->Describe(config::CodeKind::kMod, "alex.pomodoro", put2.hash);
  bool shows_change = false, whole_other = false;
  for (const config::ApprovalFileText& file : change.view.files) {
    shows_change = shows_change || (file.path == "sub/deep.js" && file.is_change);
    whole_other = whole_other || (file.path != "sub/deep.js" && !file.text.empty());
  }
  Check(change.ok && shows_change && !whole_other, "it shows what changed against the approved version, not every file again");
  const config::ApprovalOutcome second = w.Approve(config::CodeKind::kMod, "alex.pomodoro", put2.hash, 300);
  const crescent::TrustLookup record = w.trust->store().Get(config::CodeKind::kMod, "alex.pomodoro");
  Check(second.ok && record.kind == crescent::TrustLookup::Kind::kPresent && record.record.hash == put2.hash && record.record.n == 2, "the second approval is counted 2");
  Check(ReadText(w.ModDestination("alex.pomodoro").AppendASCII("sub/deep.js")) == "// deeper\n", "and puts the new files in place");

  // A version that is not in quarantine cannot be approved.
  const std::map<std::string, std::string> before = Snapshot(w.root);
  const config::ApprovalOutcome none = w.Approve(config::CodeKind::kMod, "alex.pomodoro", std::string(64, 'a'), 400);
  Check(!none.ok && Snapshot(w.root) == before, "a hash that is not waiting is refused and changes nothing");
}

void BoostAndScriptApproval() {
  World w;
  const base::FilePath boost = w.source.AppendASCII("boost");
  CHECK(Write(boost.AppendASCII("boost.toml"), "name = \"Wide mail\"\nsites = [\"mail.example.test\"]\n"));
  CHECK(Write(boost.AppendASCII("script.js"), "document.title = 'x';\n"));
  const config::QuarantinePut put = w.Put(config::CodeKind::kBoost, "mail.example.test", boost);
  Check(put.ok, "a boost with a script is put in quarantine");
  const crescent::CodeDescription description = w.trust->Describe(config::CodeKind::kBoost, "mail.example.test", put.hash);
  Check(description.ok && description.view.must_read_to_end && description.view.can_read_to_end && !description.view.runs_inside.empty(), "its script has to be read to its end, and the dialog says where it runs");
  Check(w.Approve(config::CodeKind::kBoost, "mail.example.test", put.hash).ok, "approving it");
  const base::FilePath destination = w.config_folder.AppendASCII("superboosts").AppendASCII("mail.example.test");
  Check(FilesUnder(destination) == std::set<std::string>({"boost.toml", "script.js"}) && ModeOf(destination.AppendASCII("script.js")) == 0644, "puts exactly its files in superboosts/<site>/");

  const base::FilePath script = w.source.AppendASCII("ci-status");
  CHECK(Write(script, "#!/bin/sh\necho ok\n", 0755));
  const config::QuarantinePut script_put = w.Put(config::CodeKind::kScript, "ci-status", script);
  Check(script_put.ok && w.Approve(config::CodeKind::kScript, "ci-status", script_put.hash, 110).ok, "a script is approved");
  const base::FilePath installed = w.config_folder.AppendASCII("scripts").AppendASCII("ci-status");
  Check(ReadText(installed) == "#!/bin/sh\necho ok\n" && ModeOf(installed) == 0755, "it is scripts/<id>, executable because its manifest said so");
  Check(w.trust->StateOf(config::CodeKind::kScript, "ci-status") == CodeTrust::State::kApproved, "and approved");
}

// The history of the config folder (config_history.h) lists what an approval puts in place as one, from the installer itself.
void ApprovalsInTheHistory() {
  World w;
  CHECK(Write(w.config_folder.AppendASCII("superboosts").AppendASCII("mail.example.test").AppendASCII("zap.css"), "a { color: red }\n"));  // goes with the older version
  crescent::ConfigHistory history(w.data, w.config_folder, base::FilePath(), base::DoNothing());
  history.ServeThisSequence();
  history.Start({}, std::string());
  const auto changes = [&] {
    history.Record();
    std::string out;
    for (const config::HistoryRow& row : crescent::ReadConfigHistoryRows(w.data, 50).rows) out += row.source + " ";
    return out;
  };
  const base::FilePath boost = w.source.AppendASCII("boost");
  CHECK(Write(boost.AppendASCII("boost.toml"), "name = \"Wide mail\"\nsites = [\"mail.example.test\"]\n"));
  CHECK(Write(boost.AppendASCII("script.js"), "document.title = 'x';\n"));
  const config::QuarantinePut put = w.Put(config::CodeKind::kBoost, "mail.example.test", boost);
  Check(changes().empty(), "what waits is no change of the config folder");
  Check(w.Approve(config::CodeKind::kBoost, "mail.example.test", put.hash).ok && changes() == "approval ", "an approved boost, with the file that went, is one change by an approval: " + changes());
  CHECK(Write(w.source.AppendASCII("ci-status"), "#!/bin/sh\necho ok\n", 0755));
  const config::QuarantinePut script = w.Put(config::CodeKind::kScript, "ci-status", w.source.AppendASCII("ci-status"));
  Check(w.Approve(config::CodeKind::kScript, "ci-status", script.hash).ok && changes() == "approval approval ", "a script: " + changes());
  const config::QuarantinePut mod = w.Put(config::CodeKind::kMod, "alex.pomodoro", w.MakeMod("pomodoro", "alex.pomodoro"));
  Check(w.Approve(config::CodeKind::kMod, "alex.pomodoro", mod.hash).ok && changes() == "approval approval approval ", "a mod, which has no text there: " + changes());
}

// ---- What an approval does not do ----

void ApprovedModIsOff() {
  World w;
  const base::FilePath src = w.MakeMod("pomodoro", "alex.pomodoro");
  const config::QuarantinePut put = w.Put(config::CodeKind::kMod, "alex.pomodoro", src);
  Check(w.Approve(config::CodeKind::kMod, "alex.pomodoro", put.hash).ok, "the mod is approved");

  TestingPrefServiceSimple prefs;
  crescent::RegisterModsPrefs(prefs.registry());
  CountingHost host;
  base::FilePath profile = w.root.AppendASCII("profile");
  CHECK(base::CreateDirectory(profile));
  crescent::ModsEngineOptions options;
  options.config_folder = w.config_folder;
  options.profile_path = profile;
  options.staging_root = profile.AppendASCII("Crescent Mods");
  auto runner = base::ThreadPool::CreateSequencedTaskRunner({base::MayBlock()});
  ModsEngine engine(options, &prefs, &host, runner);
  bool done = false;
  engine.RescanThen(base::BindLambdaForTesting([&] { done = true; }));
  CHECK(WaitUntil([&] { return done; }));
  CHECK(WaitUntil([&] { return !engine.Busy(); }));
  const crescent::ModStatus* status = engine.StatusOf("alex.pomodoro");
  Check(status != nullptr && status->state == config::ModState::kOff && !status->on && !status->running, "the approved mod is listed, and it is off");
  Check(status && status->hash == put.hash, "with the hash that was approved");
  Check(!engine.RecordOf("alex.pomodoro").has_value(), "nothing is kept of it as on: approving does not turn a mod on");
  Check(host.loads == 0 && host.enables == 0, "and the extension system was asked for nothing");

  // A mod that was on, approved in a new version: it is "changed" and off, and loads nothing.
  const base::FilePath next = w.MakeMod("pomodoro2", "alex.pomodoro", {{"notes.txt", "new\n"}});
  const config::QuarantinePut put2 = w.Put(config::CodeKind::kMod, "alex.pomodoro", next, 20);
  base::DictValue entry;
  entry.Set("on", true);
  entry.Set("approved", put.hash);
  ScopedDictPrefUpdate(&prefs, crescent::kModsPref)->Set("alex.pomodoro", std::move(entry));
  Check(w.Approve(config::CodeKind::kMod, "alex.pomodoro", put2.hash, 120).ok, "a new version of a mod that was on is approved");
  done = false;
  engine.RescanThen(base::BindLambdaForTesting([&] { done = true; }));
  CHECK(WaitUntil([&] { return done; }));
  CHECK(WaitUntil([&] { return !engine.Busy(); }));
  const crescent::ModStatus* changed = engine.StatusOf("alex.pomodoro");
  Check(changed != nullptr && changed->state == config::ModState::kChanged && !changed->running, "it is listed as changed, needing its own turn on");
  Check(host.loads == 0, "and nothing was loaded");
}

void EditedApprovedItemIsLocal() {
  World w;
  const base::FilePath src = w.MakeMod("pomodoro", "alex.pomodoro");
  Check(w.trust->StateOf(config::CodeKind::kMod, "alex.pomodoro") == CodeTrust::State::kNotApproved, "an item that was never approved is not approved");
  const config::QuarantinePut put = w.Put(config::CodeKind::kMod, "alex.pomodoro", src);
  Check(w.Approve(config::CodeKind::kMod, "alex.pomodoro", put.hash).ok && w.trust->StateOf(config::CodeKind::kMod, "alex.pomodoro") == CodeTrust::State::kApproved, "an approved item is approved");
  const base::FilePath file = w.ModDestination("alex.pomodoro").AppendASCII("manifest.json");
  CHECK(Write(file, ReadText(file) + "\n"));
  Check(w.trust->StateOf(config::CodeKind::kMod, "alex.pomodoro") == CodeTrust::State::kLocal, "one byte edited by hand and it is local");
  CHECK(Write(w.ModDestination("alex.pomodoro").AppendASCII("added.js"), "x"));
  CHECK(Write(file, ReadText(file).substr(0, ReadText(file).size() - 1)));
  Check(w.trust->StateOf(config::CodeKind::kMod, "alex.pomodoro") == CodeTrust::State::kLocal, "and so is one with a file added, however it looks otherwise");
  Check(base::DeletePathRecursively(w.ModDestination("alex.pomodoro")) && w.trust->StateOf(config::CodeKind::kMod, "alex.pomodoro") == CodeTrust::State::kNotApproved,
        "and one that was removed has an approval and no files behind it, which approves nothing");
}

// ---- A store that fails closed ----

void NoSealingNoApproval() {
  // The Keychain would not give the key: the first approval is refused before a byte reaches the config folder. (It used to copy the files and then say it could not write the approval.)
  World w(crescent::keychain_testing::RefusedEncryptor());
  const base::FilePath src = w.MakeMod("pomodoro", "alex.pomodoro");
  const config::QuarantinePut put = w.Put(config::CodeKind::kMod, "alex.pomodoro", src);
  Check(put.ok, "a mod waits (quarantine needs no key)");
  Check(!w.trust->store().CanSeal(), "the store cannot seal");
  const std::map<std::string, std::string> config_before = Snapshot(w.config_folder);
  const config::ApprovalOutcome outcome = w.Approve(config::CodeKind::kMod, "alex.pomodoro", put.hash);
  Check(!outcome.ok && outcome.error.find("Keychain") != std::string::npos, "the approval is refused, with a sentence that names the key");
  Check(Snapshot(w.config_folder) == config_before && !base::PathExists(w.ModDestination("alex.pomodoro")), "nothing was installed");
  Check(!base::PathExists(w.StorePath()), "and no store was made");
  // The same item with the key given.
  CodeTrust allowed(w.data, w.config_folder, crescent::keychain_testing::AllowedEncryptor());
  Check(allowed.store().CanSeal() && allowed.Approve(CodeTrustTestAccess::Click(), config::CodeKind::kMod, "alex.pomodoro", put.hash, w.Shown(config::CodeKind::kMod, "alex.pomodoro", put.hash), w.At(100)).ok, "with the key given it goes through");
}

void StoreOnLinksAndErrors() {
  // Nothing there is "absent" only when the system says so.
  {
    World w;
    Check(w.trust->store().Get(config::CodeKind::kMod, "alex.pomodoro").kind == crescent::TrustLookup::Kind::kAbsent, "no store folder: absent");
    CHECK(base::CreateDirectory(w.data.AppendASCII("Crescent Sync")));
    Check(w.trust->store().Get(config::CodeKind::kMod, "alex.pomodoro").kind == crescent::TrustLookup::Kind::kAbsent, "a store folder with no store: absent");
    Check(w.trust->store().List().whole, "and the list is whole and empty");
  }
  // A folder that cannot be looked at is an error, not "never approved".
  if (geteuid() != 0) {
    World w;
    CHECK(base::CreateDirectory(w.data.AppendASCII("Crescent Sync")));
    CHECK(chmod(w.data.value().c_str(), 0) == 0);
    const crescent::TrustLookup lookup = w.trust->store().Get(config::CodeKind::kMod, "alex.pomodoro");
    const bool list_whole = w.trust->store().List().whole;
    chmod(w.data.value().c_str(), 0700);
    Check(lookup.kind == crescent::TrustLookup::Kind::kError && !list_whole, "a data folder that cannot be searched is an error, not absent");
  }
  // Crescent Sync as a file, as a link.
  {
    World w;
    CHECK(Write(w.data.AppendASCII("Crescent Sync"), "x"));
    Check(w.trust->store().Get(config::CodeKind::kMod, "alex.pomodoro").kind == crescent::TrustLookup::Kind::kError, "Crescent Sync that is a file is an error");
  }
  {
    World w;
    const base::FilePath elsewhere = w.root.AppendASCII("elsewhere");
    CHECK(base::CreateDirectory(elsewhere));
    CHECK(symlink(elsewhere.value().c_str(), w.data.AppendASCII("Crescent Sync").value().c_str()) == 0);
    std::string error;
    Check(w.trust->store().Get(config::CodeKind::kMod, "alex.pomodoro").kind == crescent::TrustLookup::Kind::kError, "Crescent Sync that is a link is an error");
    config::TrustRecord record;
    record.hash = std::string(64, 'a');
    record.n = 1;
    record.approved_at = 1;
    Check(!w.trust->store().Put(config::CodeKind::kMod, "alex.pomodoro", record, &error) && FilesUnder(elsewhere).empty(), "and nothing is written through it");
  }
  // The store file as a link, and with a second name.
  {
    World w;
    const base::FilePath src = w.MakeMod("pomodoro", "alex.pomodoro");
    const config::QuarantinePut put = w.Put(config::CodeKind::kMod, "alex.pomodoro", src);
    Check(w.Approve(config::CodeKind::kMod, "alex.pomodoro", put.hash).ok, "approved once");
    const base::FilePath copy = w.root.AppendASCII("store-copy");
    CHECK(base::CopyFile(w.StorePath(), copy));
    CHECK(base::DeleteFile(w.StorePath()));
    CHECK(symlink(copy.value().c_str(), w.StorePath().value().c_str()) == 0);
    Check(w.trust->store().Get(config::CodeKind::kMod, "alex.pomodoro").kind == crescent::TrustLookup::Kind::kError, "a store that is a link is an error");
    Check(!w.trust->store().List().whole, "also for the list");
    config::TrustRecord record;
    record.hash = std::string(64, 'b');
    record.n = 2;
    record.approved_at = 2;
    std::string error;
    Check(!w.trust->store().Put(config::CodeKind::kMod, "alex.pomodoro", record, &error), "and nothing is written through it");
    CHECK(base::DeleteFile(w.StorePath()));
    CHECK(base::CopyFile(copy, w.StorePath()));
    CHECK(base::SetPosixFilePermissions(w.StorePath(), 0600));
    Check(w.trust->store().Get(config::CodeKind::kMod, "alex.pomodoro").kind == crescent::TrustLookup::Kind::kPresent, "(the same file as a plain file is read)");
    const base::FilePath other_name = w.root.AppendASCII("other-name");
    CHECK(link(w.StorePath().value().c_str(), other_name.value().c_str()) == 0);
    Check(w.trust->store().Get(config::CodeKind::kMod, "alex.pomodoro").kind == crescent::TrustLookup::Kind::kError, "a store with a second name is an error");
    Check(!w.trust->store().Put(config::CodeKind::kMod, "alex.pomodoro", record, &error), "and is not written");
  }
}

// What a transaction record names, made by hand for the states a crash leaves.
config::TrustTransaction HandMade(const std::string& id, const std::string& new_hash, const std::string& old_hash, int64_t n) {
  config::TrustTransaction transaction;
  transaction.kind = config::CodeKind::kMod;
  transaction.id = id;
  transaction.new_hash = new_hash;
  transaction.pending.hash = new_hash;
  transaction.pending.n = n;
  transaction.pending.approved_at = 70;
  transaction.pending.origin.from = config::OriginFrom::kFolder;  // a record needs a valid origin: where it came from, and when
  transaction.pending.origin.folder = "/from/elsewhere";
  transaction.pending.origin.at = 70;
  transaction.had_old = !old_hash.empty();
  transaction.old_hash = old_hash;
  transaction.staged = config::StagedName("0123456789abcdef");
  transaction.parked = config::ParkedName("fedcba9876543210");
  return transaction;
}

void TransactionOrder() {
  World w;
  const base::FilePath first = w.MakeMod("v1", "alex.pomodoro", {{"notes.txt", "one\n"}});
  const config::QuarantinePut put1 = w.Put(config::CodeKind::kMod, "alex.pomodoro", first, 1);
  Check(w.Approve(config::CodeKind::kMod, "alex.pomodoro", put1.hash, 10).ok, "version one is approved");
  Check(w.trust->store().ListTransactions().transactions.empty() && w.trust->store().ListTransactions().whole, "and no record of an approval under way is left");
  const base::FilePath second = w.MakeMod("v2", "alex.pomodoro", {{"notes.txt", "two\n"}});
  const config::QuarantinePut put2 = w.Put(config::CodeKind::kMod, "alex.pomodoro", second, 2);
  // The files cannot be published: mods/<id> is a link now. Nothing changes and no record is left; the approval is the one it was.
  const base::FilePath destination = w.ModDestination("alex.pomodoro");
  const base::FilePath held = w.root.AppendASCII("held");
  CHECK(base::Move(destination, held));
  CHECK(symlink(held.value().c_str(), destination.value().c_str()) == 0);
  const config::ApprovalOutcome failed = w.Approve(config::CodeKind::kMod, "alex.pomodoro", put2.hash, 20);
  const crescent::TrustLookup record = w.trust->store().Get(config::CodeKind::kMod, "alex.pomodoro");
  Check(!failed.ok && !failed.error.empty(), "an install that cannot be done is refused");
  Check(record.kind == crescent::TrustLookup::Kind::kPresent && record.record.hash == put1.hash && record.record.n == 1, "and the approval is the one it was: version one, counted 1");
  Check(w.trust->store().ListTransactions().transactions.empty(), "and the record of the failed approval is gone");
  CHECK(base::DeleteFile(destination));
  CHECK(base::Move(held, destination));
  // v2 failed, then v3 is reviewed: the baseline is version one, the last approval whose files were read back.
  const base::FilePath third = w.MakeMod("v3", "alex.pomodoro", {{"notes.txt", "three\n"}});
  const config::QuarantinePut put3 = w.Put(config::CodeKind::kMod, "alex.pomodoro", third, 3);
  const crescent::CodeDescription view3 = w.trust->Describe(config::CodeKind::kMod, "alex.pomodoro", put3.hash);
  bool changed = false;
  for (const config::ApprovalFileText& file : view3.view.files) changed = changed || (file.path == "notes.txt" && file.is_change);
  Check(view3.ok && view3.view.version_line.find("you approved version 1") != std::string::npos && changed, "the next version is shown against version one, not against the one that failed");
  // A copy of the approved files that was edited by hand is no baseline: the review shows whole files, and names no approved version.
  CHECK(Write(w.ModDestination("alex.pomodoro").AppendASCII("notes.txt"), "edited by hand\n"));
  const crescent::CodeDescription by_hand = w.trust->Describe(config::CodeKind::kMod, "alex.pomodoro", put3.hash);
  Check(by_hand.ok && by_hand.view.version_line.find("you approved") == std::string::npos, "an approved copy that was edited by hand is no baseline for the next review");
  // A first approval that fails leaves no record at all.
  World v;
  const base::FilePath only = v.MakeMod("only", "alex.only");
  const config::QuarantinePut put = v.Put(config::CodeKind::kMod, "alex.only", only);
  CHECK(Write(v.config_folder.AppendASCII("mods"), "a file where the folder goes"));
  const config::ApprovalOutcome none = v.Approve(config::CodeKind::kMod, "alex.only", put.hash);
  Check(!none.ok && v.trust->store().Get(config::CodeKind::kMod, "alex.only").kind == crescent::TrustLookup::Kind::kAbsent && v.trust->store().ListTransactions().transactions.empty(),
        "a first approval that cannot be installed leaves no record");
}

void WhatACrashLeft() {
  const std::string id = "alex.pomodoro";
  // 1. The old copy was moved aside and the new one was not named yet: the old copy comes back, the half-made copy goes, the record goes, the version still waits.
  {
    World w;
    const base::FilePath v1 = w.MakeMod("v1", id, {{"notes.txt", "one\n"}});
    const config::QuarantinePut put1 = w.Put(config::CodeKind::kMod, id, v1, 1);
    CHECK(w.Approve(config::CodeKind::kMod, id, put1.hash, 10).ok);
    const base::FilePath v2 = w.MakeMod("v2", id, {{"notes.txt", "two\n"}});
    const config::QuarantinePut put2 = w.Put(config::CodeKind::kMod, id, v2, 2);
    const base::FilePath mods = w.config_folder.AppendASCII("mods");
    const config::TrustTransaction transaction = HandMade(id, put2.hash, put1.hash, 2);
    CHECK(base::Move(w.ModDestination(id), mods.AppendASCII(transaction.parked)));
    CHECK(Write(mods.AppendASCII(transaction.staged).AppendASCII("half.js"), "half"));
    std::string error;
    CHECK(w.trust->store().PutTransaction(transaction, &error)) << error;
    const crescent::CodeRecovery recovery = w.trust->RecoverTransactions();
    Check(recovery.problems.empty() && recovery.rolled_back == 1 && recovery.committed == 0, "a cut-short approval before the new files were in place is rolled back");
    Check(ReadText(w.ModDestination(id).AppendASCII("notes.txt")) == "one\n" && config::ConfigItemHash(w.config_folder.AsUTF8Unsafe(), config::CodeKind::kMod, id) == put1.hash,
          "the old copy is back where it was");
    Check(!base::PathExists(mods.AppendASCII(transaction.staged)) && !base::PathExists(mods.AppendASCII(transaction.parked)), "the half-made copy and the parking place are gone");
    Check(w.trust->store().ListTransactions().transactions.empty() && w.trust->store().Get(config::CodeKind::kMod, id).record.hash == put1.hash, "the record is gone, and the approval is still version one");
    Check(w.trust->StateOf(config::CodeKind::kMod, id) == CodeTrust::State::kApproved, "and the item is approved as it was");
    const config::ApprovalOutcome then = w.Approve(config::CodeKind::kMod, id, put2.hash, 50);
    Check(then.ok && !then.record_left && config::ConfigItemHash(w.config_folder.AsUTF8Unsafe(), config::CodeKind::kMod, id) == put2.hash, "approving then goes through, and no record is left");
  }
  // 2. The new files were published and the crash came before the approval was recorded: they were read back at the destination, so they are recorded now.
  {
    World w;
    const base::FilePath v1 = w.MakeMod("v1", id, {{"notes.txt", "one\n"}});
    const config::QuarantinePut put1 = w.Put(config::CodeKind::kMod, id, v1, 1);
    CHECK(w.Approve(config::CodeKind::kMod, id, put1.hash, 10).ok);
    const base::FilePath v2 = w.MakeMod("v2", id, {{"notes.txt", "two\n"}});
    const config::QuarantinePut put2 = w.Put(config::CodeKind::kMod, id, v2, 2);
    const base::FilePath mods = w.config_folder.AppendASCII("mods");
    const config::TrustTransaction transaction = HandMade(id, put2.hash, put1.hash, 2);
    CHECK(base::Move(w.ModDestination(id), mods.AppendASCII(transaction.parked)));
    CHECK(base::CopyDirectory(v2, w.ModDestination(id), true));
    Check(config::ConfigItemHash(w.config_folder.AsUTF8Unsafe(), config::CodeKind::kMod, id) == put2.hash, "the new files are in place");
    std::string error;
    CHECK(w.trust->store().PutTransaction(transaction, &error)) << error;
    const crescent::CodeRecovery recovery = w.trust->RecoverTransactions();
    Check(recovery.problems.empty() && recovery.committed == 1, "a cut-short approval whose files are in place is finished");
    const crescent::TrustLookup record = w.trust->store().Get(config::CodeKind::kMod, id);
    Check(record.kind == crescent::TrustLookup::Kind::kPresent && record.record.hash == put2.hash && record.record.n == 2, "and recorded: version two, counted 2");
    Check(!base::PathExists(mods.AppendASCII(transaction.parked)) && w.trust->store().ListTransactions().transactions.empty(), "the parked copy and the record are gone");
  }
  // 3. Neither: the destination is something else and the old copy is parked. Nothing is changed, and the paths are named.
  {
    World w;
    const base::FilePath v1 = w.MakeMod("v1", id, {{"notes.txt", "one\n"}});
    const config::QuarantinePut put1 = w.Put(config::CodeKind::kMod, id, v1, 1);
    CHECK(w.Approve(config::CodeKind::kMod, id, put1.hash, 10).ok);
    const base::FilePath v2 = w.MakeMod("v2", id, {{"notes.txt", "two\n"}});
    const config::QuarantinePut put2 = w.Put(config::CodeKind::kMod, id, v2, 2);
    const base::FilePath mods = w.config_folder.AppendASCII("mods");
    const config::TrustTransaction transaction = HandMade(id, put2.hash, put1.hash, 2);
    CHECK(base::Move(w.ModDestination(id), mods.AppendASCII(transaction.parked)));
    CHECK(Write(w.ModDestination(id).AppendASCII("mine.txt"), "mine\n"));
    std::string error;
    CHECK(w.trust->store().PutTransaction(transaction, &error)) << error;
    const std::map<std::string, std::string> before = Snapshot(w.config_folder);
    const crescent::CodeRecovery recovery = w.trust->RecoverTransactions();
    Check(recovery.problems.size() == 1 && recovery.problems.front().find(transaction.parked) != std::string::npos && recovery.stuck_mods.size() == 1, "what cannot be settled is named, with its paths");
    Check(Snapshot(w.config_folder) == before && w.trust->store().ListTransactions().transactions.size() == 1, "and nothing is changed, the record stays");
    const config::ApprovalOutcome refused = w.Approve(config::CodeKind::kMod, id, put2.hash, 60);
    Check(!refused.ok && refused.record_left && Snapshot(w.config_folder) == before, "an approval of that item is refused until a person has looked, and says a record is left");
    Check(recovery.whole, "every record was read, so what it does not name is settled");
  }
  // 4. No record: nothing is touched. A person's own folders with such names are theirs.
  {
    World w;
    const base::FilePath src = w.MakeMod("pomodoro", id);
    const config::QuarantinePut put = w.Put(config::CodeKind::kMod, id, src);
    const base::FilePath mods = w.config_folder.AppendASCII("mods");
    CHECK(Write(mods.AppendASCII(".replaced-alex.pomodoro").AppendASCII("mine.txt"), "mine\n"));
    CHECK(Write(mods.AppendASCII(".approving-draft").AppendASCII("half.js"), "half"));
    const std::map<std::string, std::string> before = Snapshot(w.config_folder);
    const crescent::CodeRecovery recovery = w.trust->RecoverTransactions();
    Check(recovery.problems.empty() && recovery.committed == 0 && recovery.rolled_back == 0 && Snapshot(w.config_folder) == before, "without a record nothing is touched");
    Check(w.Approve(config::CodeKind::kMod, id, put.hash, 50).ok && ReadText(mods.AppendASCII(".replaced-alex.pomodoro").AppendASCII("mine.txt")) == "mine\n" &&
              ReadText(mods.AppendASCII(".approving-draft").AppendASCII("half.js")) == "half",
          "and an approval leaves a person's own folders with such names alone");
  }
}

// What was shown said one origin, and the waiting version now says another: the click is not for that.
void OriginIsBound() {
  World w;
  const base::FilePath first = w.MakeMod("first", "alex.pomodoro", {{"notes.txt", "same\n"}});
  const config::QuarantinePut put = w.Put(config::CodeKind::kMod, "alex.pomodoro", first, 1);
  const config::CodeOrigin shown = w.Shown(config::CodeKind::kMod, "alex.pomodoro", put.hash);
  CHECK(put.ok && shown.folder == first.AsUTF8Unsafe());
  CHECK(base::DeletePathRecursively(w.Incoming().AppendASCII("mod.alex.pomodoro")));
  const base::FilePath second = w.MakeMod("second", "alex.pomodoro", {{"notes.txt", "same\n"}});
  const config::QuarantinePut again = w.Put(config::CodeKind::kMod, "alex.pomodoro", second, 2);
  CHECK(again.ok && again.hash == put.hash);
  const std::map<std::string, std::string> before = Snapshot(w.config_folder);
  const config::ApprovalOutcome refused = w.trust->Approve(CodeTrustTestAccess::Click(), config::CodeKind::kMod, "alex.pomodoro", put.hash, shown, w.At(3));
  Check(!refused.ok && refused.origin_changed && Snapshot(w.config_folder) == before, "the same files from another origin are not approved by a click for the first");
  Check(w.Approve(config::CodeKind::kMod, "alex.pomodoro", put.hash, 4).ok, "a click for the origin shown now approves them");
}

// The record of the approval is written before anything in the config folder changes: a store that can be read and can seal but cannot write the record stops the approval with
// the config folder untouched. (A file mode on the store is no way to test it: the store sets its own file's mode when it opens.)
void NoRecordNoInstall() {
  World w;
  const base::FilePath first = w.MakeMod("v1", "alex.pomodoro", {{"notes.txt", "one\n"}});
  const config::QuarantinePut put1 = w.Put(config::CodeKind::kMod, "alex.pomodoro", first, 1);
  CHECK(w.Approve(config::CodeKind::kMod, "alex.pomodoro", put1.hash, 10).ok);
  const base::FilePath second = w.MakeMod("v2", "alex.pomodoro", {{"notes.txt", "two\n"}});
  const config::QuarantinePut put2 = w.Put(config::CodeKind::kMod, "alex.pomodoro", second, 2);
  const std::map<std::string, std::string> before = Snapshot(w.config_folder);
  CodeTrustTestAccess::FailTransactionWrites(true);
  const config::ApprovalOutcome refused = w.Approve(config::CodeKind::kMod, "alex.pomodoro", put2.hash, 20);
  CodeTrustTestAccess::FailTransactionWrites(false);
  Check(!refused.ok && !refused.error.empty(), "an approval whose record cannot be written is refused");
  Check(Snapshot(w.config_folder) == before, "and nothing in the config folder changed");
  Check(w.trust->store().Get(config::CodeKind::kMod, "alex.pomodoro").record.hash == put1.hash, "and the approval is still version one");
}

void LinkedUserDataFolder() {
  World w;
  const base::FilePath real = w.root.AppendASCII("real-data");
  CHECK(base::Move(w.data, real));
  CHECK(symlink(real.value().c_str(), w.data.value().c_str()) == 0);
  Check(w.trust->store().Get(config::CodeKind::kMod, "alex.pomodoro").kind == crescent::TrustLookup::Kind::kError, "a user data folder that is a link is an error, not absent");
  Check(!w.trust->store().List().whole && w.trust->store().GetTransaction(config::CodeKind::kMod, "alex.pomodoro").kind == crescent::TransactionLookup::Kind::kError, "also for the list and for the records of approvals under way");
  config::TrustRecord record;
  record.hash = std::string(64, 'a');
  record.n = 1;
  record.approved_at = 1;
  std::string error;
  Check(!w.trust->store().Put(config::CodeKind::kMod, "alex.pomodoro", record, &error), "nothing is written through it");
  Check(!base::PathExists(real.AppendASCII("Crescent Sync")), "no folder was made behind it");
}

void ApprovedCopyOfAnEnabledModStartsOff() {
  World w;
  const base::FilePath src = w.MakeMod("pomodoro", "alex.pomodoro");
  // The person's own mod, identical to the copy that comes from elsewhere, and turned on.
  const config::QuarantinePut put = w.Put(config::CodeKind::kMod, "alex.pomodoro", src);
  for (const config::ModSkeletonFile& file : config::ModSkeleton("alex.pomodoro", config::ModKind::kPanel)) CHECK(Write(w.ModDestination("alex.pomodoro").AppendASCII(file.path), file.text));
  Check(config::ConfigItemHash(w.config_folder.AsUTF8Unsafe(), config::CodeKind::kMod, "alex.pomodoro") == put.hash, "the mod in mods/ is the same as the copy that waits");

  TestingPrefServiceSimple prefs;
  crescent::RegisterModsPrefs(prefs.registry());
  CountingHost host;
  const base::FilePath profile = w.root.AppendASCII("profile");
  CHECK(base::CreateDirectory(profile));
  crescent::ModsEngineOptions options;
  options.config_folder = w.config_folder;
  options.profile_path = profile;
  options.staging_root = profile.AppendASCII("Crescent Mods");
  auto runner = base::ThreadPool::CreateSequencedTaskRunner({base::MayBlock()});
  ModsEngine engine(options, &prefs, &host, runner);
  base::DictValue entry;
  entry.Set("on", true);
  entry.Set("approved", put.hash);
  ScopedDictPrefUpdate(&prefs, crescent::kModsPref)->Set("alex.pomodoro", std::move(entry));
  Check(engine.RecordOf("alex.pomodoro").has_value() && engine.RecordOf("alex.pomodoro")->on, "the mod is on in this Profile");

  // What the prompt does when Approve is pressed, for a mod: every Profile's engine turns the mod off, then the copy is approved.
  ModsEngine::HoldOff("alex.pomodoro");
  Check(engine.RecordOf("alex.pomodoro").has_value() && !engine.RecordOf("alex.pomodoro")->on, "turning off reaches the engine, and the mod is not on any more");
  Check(ModsEngine::IsHeld("alex.pomodoro"), "the mod is held off while the approval is under way");
  {
    // An engine made while the hold lasts starts with the mod off, whatever its own record says.
    TestingPrefServiceSimple other_prefs;
    crescent::RegisterModsPrefs(other_prefs.registry());
    base::DictValue other_entry;
    other_entry.Set("on", true);
    other_entry.Set("approved", put.hash);
    ScopedDictPrefUpdate(&other_prefs, crescent::kModsPref)->Set("alex.pomodoro", std::move(other_entry));
    CountingHost other_host;
    const base::FilePath other_profile = w.root.AppendASCII("other-profile");
    CHECK(base::CreateDirectory(other_profile));
    crescent::ModsEngineOptions other_options = options;
    other_options.profile_path = other_profile;
    other_options.staging_root = other_profile.AppendASCII("Crescent Mods");
    ModsEngine other(other_options, &other_prefs, &other_host, runner);
    Check(other.RecordOf("alex.pomodoro").has_value() && !other.RecordOf("alex.pomodoro")->on, "an engine that starts during the hold starts with the mod off");
    bool refused = false;
    std::string why;
    other.TurnOn("alex.pomodoro", put.hash, {}, base::BindLambdaForTesting([&](bool ok, const std::string& refusal) {
                   refused = !ok;
                   why = refusal;
                 }));
    CHECK(WaitUntil([&] { return refused; }));
    Check(why.find("being approved") != std::string::npos, "and the mod cannot be turned on during it");
    CHECK(WaitUntil([&] { return !other.Busy(); }));
  }
  Check(w.Approve(config::CodeKind::kMod, "alex.pomodoro", put.hash, 60).ok, "the identical copy is approved");
  // A record that was left keeps the mod held after the approval ended, until a whole recovery does not name it.
  ModsEngine::ReleaseHold("alex.pomodoro", /*record_left=*/true);
  Check(ModsEngine::IsHeld("alex.pomodoro"), "an approval that left a record keeps the mod held");
  ModsEngine::SettleHolds({}, /*whole=*/false);
  Check(ModsEngine::IsHeld("alex.pomodoro"), "a recovery that could not read every record releases nothing");
  ModsEngine::SettleHolds({}, /*whole=*/true);
  Check(!ModsEngine::IsHeld("alex.pomodoro"), "and the hold ends when recovery says the record is settled");
  bool done = false;
  engine.RescanThen(base::BindLambdaForTesting([&] { done = true; }));
  CHECK(WaitUntil([&] { return done; }));
  CHECK(WaitUntil([&] { return !engine.Busy(); }));
  const crescent::ModStatus* status = engine.StatusOf("alex.pomodoro");
  Check(status != nullptr && status->state == config::ModState::kOff && !status->on && !status->running, "and it is listed as off");
  Check(host.loads == 0 && host.enables == 0, "and nothing was loaded");
}

// ---- Nothing reads quarantine ----

void NothingReadsQuarantine() {
  World w;
  const base::FilePath src = w.MakeMod("planted", "alex.planted");
  const config::QuarantinePut put = w.Put(config::CodeKind::kMod, "alex.planted", src);
  Check(put.ok && base::DirectoryExists(w.Incoming().AppendASCII("mod.alex.planted").AppendASCII(put.hash)), "a mod is planted in quarantine");
  const base::FilePath script = w.source.AppendASCII("ci-planted");
  CHECK(Write(script, "#!/bin/sh\n", 0755));
  Check(w.Put(config::CodeKind::kScript, "ci-planted", script).ok, "and a script");

  TestingPrefServiceSimple prefs;
  crescent::RegisterModsPrefs(prefs.registry());
  CountingHost host;
  const base::FilePath profile = w.root.AppendASCII("profile");
  CHECK(base::CreateDirectory(profile));
  crescent::ModsEngineOptions options;
  options.config_folder = w.config_folder;
  options.profile_path = profile;
  options.staging_root = profile.AppendASCII("Crescent Mods");
  auto runner = base::ThreadPool::CreateSequencedTaskRunner({base::MayBlock()});
  ModsEngine engine(options, &prefs, &host, runner);
  bool done = false;
  engine.RescanThen(base::BindLambdaForTesting([&] { done = true; }));
  CHECK(WaitUntil([&] { return done; }));
  CHECK(WaitUntil([&] { return !engine.Busy(); }));
  Check(engine.StatusOf("alex.planted") == nullptr && engine.Statuses().empty(), "the mods engine lists no mod: it was given the config folder alone");
  Check(!base::PathExists(options.staging_root.AppendASCII("alex.planted")) && FilesUnder(options.staging_root).empty(), "nothing of it is staged");
  Check(host.loads == 0 && host.enables == 0, "and nothing is loaded");

  crescent::ConfigServiceOptions service_options;
  service_options.config_folder = w.config_folder;
  service_options.status_file = w.root.AppendASCII("config-status.json");
  crescent::ConfigService service(service_options);
  service.Start();
  Check(WaitUntil([&] { return service.loaded(); }), "the config service reads the config folder");
  Check(ReadText(service_options.status_file).find("planted") == std::string::npos, "and its status says nothing of what is planted");
  Check(!base::PathExists(w.config_folder.AppendASCII("mods")) && !base::PathExists(w.config_folder.AppendASCII("scripts")), "no folder of the config folder was made for it");
}

}  // namespace

int main(int argc, char** argv) {
  base::AtExitManager exit_manager;
  base::CommandLine::Init(argc, argv);
  TestTimeouts::Initialize();
  base::test::TaskEnvironment task_environment;
  QuarantinePaths();
  VersionsKeptAndApproved();
  SealedStore();
  ApprovalCopiesExactly();
  BoostAndScriptApproval();
  ApprovalsInTheHistory();
  ApprovedModIsOff();
  EditedApprovedItemIsLocal();
  NoSealingNoApproval();
  StoreOnLinksAndErrors();
  TransactionOrder();
  NoRecordNoInstall();
  WhatACrashLeft();
  OriginIsBound();
  LinkedUserDataFolder();
  ApprovedCopyOfAnEnabledModStartsOff();
  NothingReadsQuarantine();
  printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
