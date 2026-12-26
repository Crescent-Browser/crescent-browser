// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/profile_id_service.h"

#include <map>
#include <optional>
#include <set>
#include <utility>
#include <vector>

#include "base/files/file_enumerator.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/important_file_writer.h"
#include "base/functional/bind.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/scoped_observation.h"
#include "base/supports_user_data.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/single_thread_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/uuid.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/profiles/nuke_profile_directory_utils.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_attributes_entry.h"
#include "chrome/browser/profiles/profile_attributes_storage.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/profiles/profile_manager_observer.h"
#include "chrome/browser/profiles/profile_observer.h"
#include "components/prefs/pref_change_registrar.h"
#include "components/prefs/pref_service.h"
#include "crescent/browser_import.h"
#include "crescent/folder_registry.h"
#include "crescent/phone_sync_collect.h"
#include "crescent/profile_id_file.h"
#include "crescent/replica_slots.h"
#include "crescent/workspace_registry.h"

namespace crescent::phone_sync {
namespace {

bool IsId(const std::string& id) { return base::Uuid::ParseLowercase(id).is_valid(); }

// The preferences whose last mark was begun in this run and can be in no record yet: their changes count on in it.
std::set<const PrefService*>& OpenStretches() {
  static base::NoDestructor<std::set<const PrefService*>> open;
  return *open;
}

void CountLibraryChange(PrefService* prefs) {
  crescent::sync::ProfileStamp stamp = StampFromPref(prefs->GetDict(kSyncMarksPref));
  const bool begins = OpenStretches().insert(prefs).second || stamp.since.empty();
  stamp.Change(begins ? base::Uuid::GenerateRandomV4().AsLowercaseString().substr(0, 8) : std::string());
  prefs->SetDict(kSyncMarksPref, StampToPref(stamp));
}

// What is on disk about a Profile that has no id. Read off the UI thread.
struct Seen {
  std::optional<std::string> file_id;
  bool marker = false;   // the folder was reserved for a Hub Profile (mac_sync.cc): that Profile's id is given by the join, never made here, until the link is made
  bool pairing = false;  // this computer has a client folder: it joined a Hub
  std::set<std::string> others;  // the ids the Preferences files and the id files of the other folders hold
  bool others_unreadable = false;  // one of those files is there and cannot be read, or is not whole: it may hold any id
};

Seen Inspect(base::FilePath folder, base::FilePath user_data, std::vector<base::FilePath> other_folders) {
  Seen seen;
  std::string text;
  if (base::ReadFileToStringWithMaxSize(folder.AppendASCII(kProfileIdFile), &text, 4096)) seen.file_id = ParseProfileId(text);
  seen.marker = base::PathExists(folder.AppendASCII(kReservationFile));
  base::FileEnumerator names(user_data, /*recursive=*/false, base::FileEnumerator::DIRECTORIES);
  for (base::FilePath path = names.Next(); !path.empty(); path = names.Next()) {
    if (crescent::cloud::IsClientFolderName(path.BaseName().AsUTF8Unsafe())) seen.pairing = true;
  }
  for (const base::FilePath& other : other_folders) {
    // A folder's claim is in its Preferences and in its id file; what is there and cannot be read may hold the id, so it counts as holding it (nothing is taken until it can be read).
    if (base::PathExists(other.AppendASCII("Preferences"))) {
      if (!base::ReadFileToStringWithMaxSize(other.AppendASCII("Preferences"), &text, 16 * 1024 * 1024)) {
        seen.others_unreadable = true;
      } else if (const std::optional<std::string> id = ParseProfileSyncId(text)) {
        if (!id->empty()) seen.others.insert(*id);
      } else {
        seen.others_unreadable = true;
      }
    }
    if (base::PathExists(other.AppendASCII(kProfileIdFile))) {
      if (!base::ReadFileToStringWithMaxSize(other.AppendASCII(kProfileIdFile), &text, 4096)) {
        seen.others_unreadable = true;
      } else if (const std::optional<std::string> id = ParseProfileId(text)) {
        seen.others.insert(*id);
      } else {
        seen.others_unreadable = true;
      }
    }
  }
  return seen;
}

// Writes the file when it does not say `id`. Every file task runs on one sequence, so they happen in the order they were asked.
void EnsureFile(base::FilePath file, std::string id) {
  std::string text;
  const std::optional<std::string> on_disk = base::ReadFileToStringWithMaxSize(file, &text, 4096) ? ParseProfileId(text) : std::nullopt;
  if (ProfileIdFileNeedsWriting(on_disk, id)) base::ImportantFileWriter::WriteFileAtomically(file, SerializeProfileId(id), "CrescentProfileId");
}

class ProfileIds : public ProfileManagerObserver {
 public:
  static ProfileIds& Get() {
    static base::NoDestructor<ProfileIds> ids;
    return *ids;
  }

  void Start() {
    if (started_) return;
    started_ = true;
    auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
    if (!manager) return;
    observation_.Observe(manager);
    for (Profile* profile : manager->GetLoadedProfiles()) Watch(profile);
  }

  void WhenHasId(Profile* profile, base::OnceCallback<void(bool)> then) {
    if (!profile || !profile->IsRegularProfile()) {
      std::move(then).Run(false);
      return;
    }
    Start();
    if (IsId(profile->GetPrefs()->GetString(kProfileSyncIdPref))) {
      std::move(then).Run(true);
      return;
    }
    waiters_.push_back({profile, profile->GetWeakPtr(), std::move(then)});
    Watch(profile);  // (a Profile that was not seen yet is looked at now)
  }

  void NoteLinks(std::optional<std::map<std::string, std::string>> links) {
    links_ = std::move(links);
    if (!links_) return;
    std::vector<base::WeakPtr<Profile>> waiting;
    for (auto& [path, profile] : waiting_links_) waiting.push_back(std::move(profile));
    waiting_links_.clear();
    for (const base::WeakPtr<Profile>& profile : waiting)
      if (profile) Look(profile.get());
  }

  // The Profile's preference changed: the file follows it, wherever the change came from (a link that took the Hub Profile's id, a link that was rolled back, a purge that gave a new one).
  void PrefChanged(Profile* profile) {
    const std::string id = profile->GetPrefs()->GetString(kProfileSyncIdPref);
    const base::FilePath file = profile->GetPath().AppendASCII(kProfileIdFile);
    if (IsId(id)) {
      Runner()->PostTask(FROM_HERE, base::BindOnce(&EnsureFile, file, id));
      Settled(profile);
      return;
    }
    // Cleared on purpose (a link that never completed puts back "no id"): the file goes with it, and the Profile is looked at again.
    Runner()->PostTask(FROM_HERE, base::BindOnce([](base::FilePath file) { base::DeleteFile(file); }, file));
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&ProfileIds::LookLater, weak_.GetWeakPtr(), profile->GetWeakPtr()));
  }

  void Gone(Profile* profile) {
    looking_.erase(profile->GetPath());
    waiting_links_.erase(profile->GetPath());
    std::vector<Waiter> mine;
    for (auto it = waiters_.begin(); it != waiters_.end();) {
      if (it->raw == profile) {
        mine.push_back(std::move(*it));
        it = waiters_.erase(it);
      } else {
        ++it;
      }
    }
    for (Waiter& waiter : mine) std::move(waiter.then).Run(false);
  }

 private:
  friend class base::NoDestructor<ProfileIds>;
  ProfileIds() = default;

  struct Waiter {
    raw_ptr<Profile> raw;
    base::WeakPtr<Profile> profile;
    base::OnceCallback<void(bool)> then;
  };

  class Watcher;

  scoped_refptr<base::SequencedTaskRunner> Runner() {
    if (!runner_) runner_ = base::ThreadPool::CreateSequencedTaskRunner({base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::BLOCK_SHUTDOWN});
    return runner_;
  }

  // ProfileManagerObserver:
  void OnProfileAdded(Profile* profile) override { Watch(profile); }
  void OnProfileManagerDestroying() override { observation_.Reset(); }

  void Watch(Profile* profile);

 public:
  bool HadFile(Profile* profile) const { return had_file_.contains(profile->GetPath()); }

 private:

  void LookLater(base::WeakPtr<Profile> profile) {
    if (profile) Look(profile.get());
  }

  // The Profile is one of two that hold one id: whether it is the one that gives way (profile_id_file.h: YieldsItsId).
  bool YieldsToAnotherWithItsId(Profile* profile, const std::string& id) {
    auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
    if (!manager) return false;
    const auto created = [](const base::FilePath& path) {
      base::File::Info info;
      return base::GetFileInfo(path, &info) ? info.creation_time.InMillisecondsSinceUnixEpoch() : int64_t{0};
    };
    for (Profile* other : manager->GetLoadedProfiles()) {
      if (other == profile || !other->IsRegularProfile() || other->GetPrefs()->GetString(kProfileSyncIdPref) != id || IsProfileDirectoryMarkedForDeletion(other->GetPath())) continue;
      const std::string mine = profile->GetPath().BaseName().AsUTF8Unsafe(), theirs = other->GetPath().BaseName().AsUTF8Unsafe();
      return YieldsItsId(links_ && links_->contains(mine), links_ && links_->contains(theirs), created(profile->GetPath()), created(other->GetPath()), mine, theirs);
    }
    return false;
  }

  void Look(Profile* profile) {
    if (!profile->IsRegularProfile()) return;
    PrefService* prefs = profile->GetPrefs();
    const base::FilePath path = profile->GetPath();
    const std::string id = prefs->GetString(kProfileSyncIdPref);
    if (IsId(id)) {
      if (YieldsToAnotherWithItsId(profile, id)) {
        prefs->SetString(kProfileSyncIdPref, base::Uuid::GenerateRandomV4().AsLowercaseString());  // (a copy: it is a Profile of its own; the change settles it and its file)
        return;
      }
      Runner()->PostTask(FROM_HERE, base::BindOnce(&EnsureFile, path.AppendASCII(kProfileIdFile), id));  // (the file is made to say it: a Profile of an earlier build has none)
      Settled(profile);
      return;
    }
    if (!looking_.insert(path).second) return;
    std::vector<base::FilePath> others;
    if (auto* manager = g_browser_process->profile_manager()) {
      for (ProfileAttributesEntry* entry : manager->GetProfileAttributesStorage().GetAllProfilesAttributes()) {
        if (entry->GetPath() != path && !IsProfileDirectoryMarkedForDeletion(entry->GetPath())) others.push_back(entry->GetPath());
      }
    }
    const base::FilePath user_data = path.DirName();
    Runner()->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&Inspect, path, user_data, std::move(others)),
                                         base::BindOnce(&ProfileIds::Decide, weak_.GetWeakPtr(), profile->GetWeakPtr(), path));
  }

  void Decide(base::WeakPtr<Profile> weak, base::FilePath path, Seen seen) {
    looking_.erase(path);
    Profile* profile = weak.get();
    if (!profile) return;
    PrefService* prefs = profile->GetPrefs();
    if (IsId(prefs->GetString(kProfileSyncIdPref))) {
      Settled(profile);  // (given an id while the folder was read: the join's, or a link's)
      return;
    }
    const std::string folder = path.BaseName().AsUTF8Unsafe();
    IdFacts facts;
    facts.from_file = seen.file_id;
    facts.used_by_others = std::move(seen.others);
    facts.others_unreadable = seen.others_unreadable;
    facts.marker = seen.marker;
    if (auto* manager = g_browser_process->profile_manager()) {
      for (Profile* other : manager->GetLoadedProfiles()) {
        if (other != profile) facts.used_by_others.insert(other->GetPrefs()->GetString(kProfileSyncIdPref));
      }
    }
    facts.new_profile = profile->IsNewProfile();
    facts.pairing_on_disk = seen.pairing;
    facts.links_known = links_.has_value();
    if (links_) {
      for (const auto& [linked_folder, remote] : *links_) {
        if (linked_folder == folder) facts.linked_id = remote;
        else facts.used_by_others.insert(remote);
      }
    }
    switch (ChooseProfileId(facts)) {
      case IdChoice::kTakeFile:
        prefs->SetString(kProfileSyncIdPref, *facts.from_file);
        break;
      case IdChoice::kTakeLink:
        prefs->SetString(kProfileSyncIdPref, *facts.linked_id);
        break;
      case IdChoice::kWait:
        waiting_links_[path] = weak;  // (looked at again when the links are read)
        break;
      case IdChoice::kRetry:
        base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce(&ProfileIds::LookLater, weak_.GetWeakPtr(), weak), base::Seconds(30));
        break;
      case IdChoice::kMake:
        prefs->SetString(kProfileSyncIdPref, base::Uuid::GenerateRandomV4().AsLowercaseString());
        break;
    }
  }

  void Settled(Profile* profile) {
    std::vector<Waiter> mine;
    for (auto it = waiters_.begin(); it != waiters_.end();) {
      if (it->raw == profile) {
        mine.push_back(std::move(*it));
        it = waiters_.erase(it);
      } else {
        ++it;
      }
    }
    for (Waiter& waiter : mine) std::move(waiter.then).Run(true);
  }

  bool started_ = false;
  std::set<base::FilePath> had_file_;  // the folders that had their id file when the Profile was first seen (before this service wrote one)
  scoped_refptr<base::SequencedTaskRunner> runner_;
  std::set<base::FilePath> looking_;                             // folders being read
  std::map<base::FilePath, base::WeakPtr<Profile>> waiting_links_;  // Profiles that wait for the links
  std::optional<std::map<std::string, std::string>> links_;
  std::vector<Waiter> waiters_;
  base::ScopedObservation<ProfileManager, ProfileManagerObserver> observation_{this};
  base::WeakPtrFactory<ProfileIds> weak_{this};
};

// One for each regular Profile: follows its preference, so that the file follows it, and tells the service when the Profile goes.
class ProfileIds::Watcher : public base::SupportsUserData::Data, public ProfileObserver {
 public:
  static constexpr char kKey[] = "crescent.profile_id_watcher";
  explicit Watcher(Profile* profile) : profile_(profile) {
    profile_observation_.Observe(profile);
    registrar_.Init(profile->GetPrefs());
    registrar_.Add(kProfileSyncIdPref, base::BindRepeating(&Watcher::Changed, base::Unretained(this)));
    // Every change of what sync reads of the Profile is counted in the same write (kSyncMarksPref); the first count is made now, so that these preferences are known from an older copy of them from the start.
    for (const char* key : {kWorkspaceRegistryPref, kSidebarFoldersPref, kKeptPinsPref, kImportedLibraryPref}) registrar_.Add(key, base::BindRepeating(&CountLibraryChange, base::Unretained(profile->GetPrefs())));
    if (StampFromPref(profile->GetPrefs()->GetDict(kSyncMarksPref)).Now().empty()) CountLibraryChange(profile->GetPrefs());
  }
  // ProfileObserver:
  void OnProfileWillBeDestroyed(Profile* profile) override {
    registrar_.RemoveAll();  // (the preferences go before this does)
    MarkMayBeRecorded(profile->GetPrefs());  // (nothing is kept of it: another Profile's preferences may get this address)
    profile_observation_.Reset();
    ProfileIds::Get().Gone(profile);
    profile_ = nullptr;
  }

 private:
  void Changed() {
    if (profile_) ProfileIds::Get().PrefChanged(profile_);
  }
  raw_ptr<Profile> profile_;
  PrefChangeRegistrar registrar_;
  base::ScopedObservation<Profile, ProfileObserver> profile_observation_{this};
};

void ProfileIds::Watch(Profile* profile) {
  if (!profile->IsRegularProfile()) return;
  if (!profile->GetUserData(Watcher::kKey)) {
    // The first sight of the Profile, before this service has written anything in its folder: whether the file is there already.
    if (base::PathExists(profile->GetPath().AppendASCII(kProfileIdFile))) had_file_.insert(profile->GetPath());
    profile->SetUserData(Watcher::kKey, std::make_unique<Watcher>(profile));
  }
  Look(profile);
}

}  // namespace

bool ProfileHadIdFile(Profile* profile) { return profile && ProfileIds::Get().HadFile(profile); }

void StartProfileIdService() { ProfileIds::Get().Start(); }

void WhenProfileHasId(Profile* profile, base::OnceCallback<void(bool)> then) { ProfileIds::Get().WhenHasId(profile, std::move(then)); }

void NoteHubLinks(std::optional<std::map<std::string, std::string>> links) { ProfileIds::Get().NoteLinks(std::move(links)); }

void MarkMayBeRecorded(PrefService* prefs) { OpenStretches().erase(prefs); }

void NoteRecordWritten(const std::map<std::string, std::string>& made_with) {
  auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  if (!manager) return;
  for (Profile* profile : manager->GetLoadedProfiles()) {
    if (!profile->IsRegularProfile()) continue;
    const auto mark = made_with.find(profile->GetPrefs()->GetString(kProfileSyncIdPref));
    if (mark == made_with.end()) continue;
    crescent::sync::ProfileStamp stamp = StampFromPref(profile->GetPrefs()->GetDict(kSyncMarksPref));
    if (stamp.Written(mark->second)) profile->GetPrefs()->SetDict(kSyncMarksPref, StampToPref(stamp));
  }
}

}  // namespace crescent::phone_sync
