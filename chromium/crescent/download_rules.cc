// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/download_rules.h"

#include <map>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "base/base_paths.h"
#include "base/command_line.h"
#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/i18n/time_formatting.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/path_service.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/stringprintf.h"
#include "base/strings/utf_string_conversions.h"
#include "base/supports_user_data.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "build/build_config.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/download/download_crx_util.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/common/chrome_paths.h"
#include "chrome/common/chrome_paths_internal.h"
#include "components/download/public/common/download_item.h"
#include "content/public/browser/browser_thread.h"
#include "content/public/browser/download_item_utils.h"
#include "content/public/browser/download_manager.h"
#include "crescent/config_service.h"
#include "crescent/download_cleanup.h"
#include "crescent/download_rules_files.h"
#include "crescent/download_rules_hook.h"
#include "crescent/library_profile_observer.h"
#include "crescent/link_file_routes.h"
#include "crescent/notices.h"
#include "crescent/script_runner.h"
#include "net/base/registry_controlled_domains/registry_controlled_domain.h"
#include "url/gurl.h"
#include <native/core/config/places.h>
#if BUILDFLAG(IS_MAC)
#include "crescent/download_rules_mac.h"
#endif

namespace crescent {
namespace {

constexpr char kRuleDataKey[] = "crescent.download_rule";

struct RuleData : base::SupportsUserData::Data {
  RuleData();
  ~RuleData() override;
  config::DownloadPlan plan;
  base::FilePath directory;          // where the download was to go with the rule
  base::FilePath default_directory;  // what Chromium chose, for a rule that has to be left out after all
  base::FilePath default_name;
};

RuleData::RuleData() = default;
RuleData::~RuleData() = default;

RuleData* DataOf(download::DownloadItem* item) {
  return static_cast<RuleData*>(item->GetUserData(kRuleDataKey));
}

constexpr config::Os ThisOs() {
#if BUILDFLAG(IS_MAC)
  return config::Os::kMac;
#elif BUILDFLAG(IS_WIN)
  return config::Os::kWindows;
#else
  return config::Os::kLinux;
#endif
}

void Say(Profile* profile, const std::string& text) {
  if (!profile || text.empty()) return;
  BrowserWindowInterface* found = nullptr;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* browser) {
    if (browser->GetProfile() != profile || browser->GetType() != BrowserWindowInterface::TYPE_NORMAL) return true;
    found = browser;
    return false;
  });
  if (found) ShowTextNotice(found, base::UTF8ToUTF16(text));
}

config::DownloadsResolved CurrentRules() {
  ConfigService* service = ConfigService::Get();
  const config::Value* merged = service ? service->merged(config::kDownloadsFileName) : nullptr;
  return merged ? config::ResolveDownloads(*merged, FileRouteNormalizer()) : config::DownloadsResolved();
}

// The places that cost no call to the system; Documents, Desktop and Downloads are filled on a sequence that may block.
config::PlaceInputs PlacesNow() {
  config::PlaceInputs places;
  places.os = ThisOs();
  places.home = CommandHomeFolder();
  if (ConfigService* service = ConfigService::Get()) {
    places.config_folder = service->config_folder().AsUTF8Unsafe();
    if (const config::Value* merged = service->merged(config::kPathsFileName)) places.paths = config::ResolvePaths(*merged, ThisOs()).paths;
  }
  return places;
}

void FillSystemPlaces(config::PlaceInputs* places) {
  const auto folder_text = [](int key) {
    base::FilePath folder;
    return base::PathService::Get(key, &folder) ? folder.AsUTF8Unsafe() : std::string();
  };
  base::FilePath documents;
  if (chrome::GetUserDocumentsDirectory(&documents)) places->documents = documents.AsUTF8Unsafe();
  places->desktop = folder_text(base::DIR_USER_DESKTOP);
  places->downloads = folder_text(chrome::DIR_DEFAULT_DOWNLOADS);
}

DownloadTarget DecideOnDisk(DownloadTargetRequest request) {
  FillSystemPlaces(&request.places);
  return DecideDownloadTarget(std::move(request));
}

config::DownloadSubject SubjectOf(download::DownloadItem* item, Profile* profile, const base::FilePath& file_name) {
  config::DownloadSubject subject;
  subject.off_the_record = !profile->IsRegularProfile();
  const GURL& page = item->GetTabUrl().SchemeIsHTTPOrHTTPS() ? item->GetTabUrl() : item->GetReferrerUrl();
  if (page.SchemeIsHTTPOrHTTPS()) {
    subject.page_host = page.host();
    subject.site = net::registry_controlled_domains::GetDomainAndRegistry(page, net::registry_controlled_domains::EXCLUDE_PRIVATE_REGISTRIES);
  }
  if (item->GetURL().SchemeIsHTTPOrHTTPS()) subject.file_host = item->GetURL().host();
  subject.file_stem = file_name.RemoveExtension().AsUTF8Unsafe();
  subject.file_extension = base::FilePath(file_name.Extension()).AsUTF8Unsafe();
  subject.profile = LinkRouteProfileName(LocalProfileDisplayName(profile));
  base::Time::Exploded now;
  base::Time::Now().LocalExplode(&now);
  subject.date = base::StringPrintf("%04d-%02d-%02d", now.year, now.month, now.day_of_month);
  subject.time = base::StringPrintf("%02d%02d%02d", now.hour, now.minute, now.second);
  return subject;
}

#if BUILDFLAG(IS_MAC)
// The test switches, which an official build (every release) does not have: how many seconds a day of clean-up lasts, and a folder that stands in for the Trash.
#if !defined(OFFICIAL_BUILD)
constexpr char kTestDaySwitch[] = "crescent-test-download-day";

int TestDaySeconds() {
  int seconds = 0;
  const std::string text = base::CommandLine::ForCurrentProcess()->GetSwitchValueASCII(kTestDaySwitch);
  return base::StringToInt(text, &seconds) && seconds > 0 ? seconds : 0;
}
#else
int TestDaySeconds() {
  return 0;
}
#endif

// The wall clock in milliseconds since 1970, as clean-up counts it.
int64_t CleanupNowMs() {
  const int64_t now = base::Time::Now().InMillisecondsSinceUnixEpoch();
  const int day = TestDaySeconds();
  return day ? now / day * 86400 : now;
}

TrashResult TrashOne(const config::CleanupRecord& record) {
  base::FilePath test_folder;
#if !defined(OFFICIAL_BUILD)
  test_folder = base::CommandLine::ForCurrentProcess()->GetSwitchValuePath("crescent-test-download-trash");
#endif
  return MoveDownloadToTrash(record, test_folder);
}

// Reads the whole file to see that it is the one that was downloaded, then keeps the record. Returns what to tell the person.
std::string RecordOnDisk(config::DownloadPlan plan, FinishedDownload download, base::FilePath store, std::string guid, int64_t completed_ms) {
  DownloadRecordLook look = LookAtFinishedDownload(plan, download);
  if (look.record) {
    look.record->completed_ms = completed_ms;
    RecordDownloadForCleanup(store, std::move(*look.record), guid);
  }
  return look.notice;
}
#endif

class DownloadRulesBrowser : public DownloadRulesHook, public ConfigObserver {
 public:
  static DownloadRulesBrowser& Get() {
    static base::NoDestructor<DownloadRulesBrowser> rules;  // lives as long as the browser
    return *rules;
  }

  void Start(Profile* profile) {
    ReadTrashed(profile);
    if (started_) return;
    started_ = true;
    SetDownloadRulesHook(this);
    if (ConfigService* service = ConfigService::Get()) service->AddObserver(this);
    SetDownloadCleanupRules(CurrentRules());
#if BUILDFLAG(IS_MAC)
    const int day = TestDaySeconds();
    // Once when the start has settled, then every six hours: a sweep that is more than two days after the one before moves nothing.
    first_sweep_.Start(FROM_HERE, day ? base::Seconds(day) / 2 : base::Minutes(1), base::BindOnce(&DownloadRulesBrowser::Sweep, base::Unretained(this)));
    sweeps_.Start(FROM_HERE, day ? base::Seconds(day) / 2 : base::Hours(6), base::BindRepeating(&DownloadRulesBrowser::Sweep, base::Unretained(this)));
#endif
  }

  std::string TrashedBy(Profile* profile, const std::string& guid) const {
    // A private window's Profile has the path of the regular one.
    if (!profile->IsRegularProfile()) return std::string();
    const auto found = trashed_.find(profile->GetPath());
    if (found == trashed_.end()) return std::string();
    for (const TrashedDownload& entry : found->second) {
      if (entry.guid == guid) return entry.rule_id;
    }
    return std::string();
  }

  // ConfigObserver:
  void OnConfigFileChanged(const std::string& file, const config::Value& merged, const config::FileStatus& status) override {
    if (file == config::kDownloadsFileName) SetDownloadCleanupRules(CurrentRules());
  }

  // DownloadRulesHook:
  bool Apply(download::DownloadItem* item, const base::FilePath& directory, const base::FilePath& file_name, bool folder_managed, Applied done) override {
    item->RemoveUserData(kRuleDataKey);
    Profile* profile = ProfileOf(item);
    if (!profile || !profile->IsRegularProfile()) return false;
    // An extension's own download keeps the name and folder the extension asks for, and an extension being installed is not a file of the person's.
    if (item->GetDownloadSource() == download::DownloadSource::EXTENSION_API || download_crx_util::IsTrustedExtensionDownload(profile, *item) ||
        file_name.MatchesExtension(FILE_PATH_LITERAL(".crx"))) {
      return false;
    }
    config::DownloadsResolved rules = CurrentRules();
    if (rules.rules.empty()) return false;
    DownloadTargetRequest request;
    request.subject = SubjectOf(item, profile, file_name);
    request.places = PlacesNow();
    if (!config::PlanDownload(rules, request.subject, request.places)) return false;
    request.rules = std::move(rules);
    request.folder_inputs.os = ThisOs();
    request.folder_inputs.home = request.places.home;
    request.folder_inputs.config_folder = request.places.config_folder;
    base::FilePath data_folder;
    if (base::PathService::Get(chrome::DIR_USER_DATA, &data_folder)) request.folder_inputs.data_folder = data_folder.AsUTF8Unsafe();
    request.directory = directory;
    request.file_name = file_name;
    request.folder_managed = folder_managed;
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
        base::BindOnce(&DecideOnDisk, std::move(request)),
        base::BindOnce(&DownloadRulesBrowser::Decided, weak_.GetWeakPtr(), profile->GetWeakPtr(), item->GetGuid(), directory, file_name, std::move(done)));
    return true;
  }

  bool Recheck(download::DownloadItem* item, Rechecked done) override {
    RuleData* data = DataOf(item);
    Profile* profile = ProfileOf(item);
    if (!data || !profile || data->plan.destination.real_path.empty()) return false;
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
        base::BindOnce([](config::DownloadPlan plan) {
          std::string notice;
          RecheckDownloadFolder(std::move(plan), &notice);
          return notice;
        }, data->plan),
        base::BindOnce(&DownloadRulesBrowser::Rechecked_, weak_.GetWeakPtr(), profile->GetWeakPtr(), item->GetGuid(), data->default_directory, data->default_name,
                       std::move(done)));
    return true;
  }

  void Overridden(download::DownloadItem* item) override { item->RemoveUserData(kRuleDataKey); }

  void Completed(Profile* profile, download::DownloadItem* item) {
    RuleData* data = DataOf(item);
    if (!data || !profile->IsRegularProfile()) return;
#if BUILDFLAG(IS_MAC)
    const config::DownloadPlan plan = data->plan;
    FinishedDownload finished;
    finished.folder = data->directory;
#endif
    item->RemoveUserData(kRuleDataKey);
#if BUILDFLAG(IS_MAC)
    // A place chosen in the Save panel is the person's, not the rule's.
    if (plan.clean_after_days <= 0 || item->GetTargetDisposition() == download::DownloadItem::TARGET_DISPOSITION_PROMPT) return;
    finished.file = item->GetTargetFilePath();
    finished.sha256 = item->GetHash();
    finished.size = item->GetReceivedBytes();
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE, {base::MayBlock(), base::TaskPriority::BEST_EFFORT, base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
        base::BindOnce(&RecordOnDisk, plan, std::move(finished), StoreOf(profile), item->GetGuid(), CleanupNowMs()),
        base::BindOnce(&DownloadRulesBrowser::Recorded, weak_.GetWeakPtr(), profile->GetWeakPtr()));
#endif
  }

 private:
  friend class base::NoDestructor<DownloadRulesBrowser>;
  DownloadRulesBrowser() = default;
  ~DownloadRulesBrowser() override = default;

  static Profile* ProfileOf(download::DownloadItem* item) {
    content::BrowserContext* context = content::DownloadItemUtils::GetBrowserContext(item);
    return context ? Profile::FromBrowserContext(context) : nullptr;
  }

  static download::DownloadItem* ItemOf(Profile* profile, const std::string& guid) {
    return profile ? profile->GetDownloadManager()->GetDownloadByGuid(guid) : nullptr;
  }

  static base::FilePath StoreOf(Profile* profile) { return profile->GetPath().AppendASCII(kDownloadCleanupFileName); }

  void ReadTrashed(Profile* profile) {
    if (!profile->IsRegularProfile() || !trashed_.try_emplace(profile->GetPath()).second) return;
    base::ThreadPool::PostTaskAndReplyWithResult(FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
        base::BindOnce(&ReadTrashedDownloads, StoreOf(profile)),
        base::BindOnce(&DownloadRulesBrowser::Trashed, weak_.GetWeakPtr(), profile->GetPath()));
  }

  void Trashed(const base::FilePath& profile, std::vector<TrashedDownload> trashed) { trashed_[profile] = std::move(trashed); }

#if BUILDFLAG(IS_MAC)
  void Sweep() {
    auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
    if (!manager) return;
    // With no rules too: a move that was not finished still gets its mark. With no records nothing is written.
    for (Profile* profile : manager->GetLoadedProfiles()) {
      if (!profile->IsRegularProfile()) continue;
      base::ThreadPool::PostTaskAndReplyWithResult(
          FROM_HERE, {base::MayBlock(), base::TaskPriority::BEST_EFFORT, base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
          base::BindOnce(&SweepDownloadCleanup, StoreOf(profile), CleanupNowMs(), base::BindRepeating(&TrashOne)),
          base::BindOnce(&DownloadRulesBrowser::Swept, weak_.GetWeakPtr(), profile->GetWeakPtr()));
    }
  }

  void Swept(base::WeakPtr<Profile> profile, CleanupOutcome outcome) {
    if (!profile) return;
    trashed_[profile->GetPath()] = std::move(outcome.trashed);
    if (outcome.moved.empty()) return;
    std::string text = "Moved to the Trash: " + outcome.moved.front();
    if (outcome.moved.size() > 1) text += " and " + base::NumberToString(outcome.moved.size() - 1) + " more";
    Say(profile.get(), text);
  }

  void Recorded(base::WeakPtr<Profile> profile, const std::string& notice) { Say(profile.get(), notice); }
#endif

  void Decided(base::WeakPtr<Profile> profile, const std::string& guid, const base::FilePath& directory, const base::FilePath& file_name, Applied done,
               DownloadTarget target) {
    if (download::DownloadItem* item = ItemOf(profile.get(), guid); item && target.plan && (target.folder_set || target.name_set)) {
      auto data = std::make_unique<RuleData>();
      data->plan = *target.plan;
      data->directory = target.directory;
      data->default_directory = directory;
      data->default_name = file_name;
      item->SetUserData(kRuleDataKey, std::move(data));
    }
    Say(profile.get(), target.notice);
    std::move(done).Run(target.directory, target.file_name, target.folder_set, target.name_set);
  }

  void Rechecked_(base::WeakPtr<Profile> profile, const std::string& guid, const base::FilePath& directory, const base::FilePath& file_name, Rechecked done,
                  const std::string& notice) {
    if (notice.empty()) {
      std::move(done).Run(base::FilePath(), base::FilePath());
      return;
    }
    if (download::DownloadItem* item = ItemOf(profile.get(), guid)) item->RemoveUserData(kRuleDataKey);
    Say(profile.get(), notice);
    std::move(done).Run(directory, file_name);
  }

  bool started_ = false;
  std::map<base::FilePath, std::vector<TrashedDownload>> trashed_;  // by Profile
#if BUILDFLAG(IS_MAC)
  base::OneShotTimer first_sweep_;
  base::RepeatingTimer sweeps_;
#endif
  base::WeakPtrFactory<DownloadRulesBrowser> weak_{this};
};

}  // namespace

void EnsureDownloadRules(Profile* profile) {
  DownloadRulesBrowser::Get().Start(profile);
}

std::string DownloadTrashedByRule(Profile* profile, const std::string& guid) {
  return DownloadRulesBrowser::Get().TrashedBy(profile, guid);
}

void DownloadRulesFinished(Profile* profile, download::DownloadItem* item) {
  DownloadRulesBrowser::Get().Completed(profile, item);
}

}  // namespace crescent
