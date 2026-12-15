// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/theme_sync_browser.h"

#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "base/command_line.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/no_destructor.h"
#include "base/path_service.h"
#include "base/strings/string_split.h"
#include "base/task/bind_post_task.h"
#include "base/time/time.h"
#include "build/build_config.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/lifetime/termination_notification.h"
#include "chrome/common/chrome_paths.h"
#include "components/prefs/pref_change_registrar.h"
#include "components/prefs/pref_service.h"
#include "crescent/config_service.h"
#include "crescent/phone_sync.h"
#include "crescent/workspace_prefs.h"

#if BUILDFLAG(IS_MAC)
#include "crescent/desktop_sync_join.h"
#include "crescent/mac_sync.h"
#include "crescent/sync_replica_service.h"
#endif

namespace crescent {

namespace {

constexpr char kMemoryFileName[] = "Crescent Theme Sync.json";

#if BUILDFLAG(IS_MAC)
// A joined computer plans from what it last pulled, so only while that is recent (it pulls every 10 seconds when the Hub answers).
constexpr base::TimeDelta kPullIsRecent = base::Seconds(60);
bool JoinedHere() { return mac_sync::MacSync::Get()->view().linked; }
#endif

bool MayWriteThemes() {
  const ConfigService* config = ConfigService::Get();
  return config && config->may_save_themes() && !config->config_folder().empty();
}

ThemeSyncHost::Place WhereThisComputerStands() {
  ThemeSyncHost::Place place;
  const PrefService* local = g_browser_process->local_state();
  place.on = local && local->GetBoolean(kSyncThemesPref);
  if (!MayWriteThemes()) return place;
#if BUILDFLAG(IS_MAC)
  if (JoinedHere()) {
    const mac_sync::View joined = mac_sync::MacSync::Get()->view();
    place.available = true;
    place.held = mac_sync::MacSync::Get()->move_paused() || joined.last_synced.is_null() || base::Time::Now() - joined.last_synced > kPullIsRecent;
    return place;
  }
#endif
  phone_sync::PhoneSync* hub = phone_sync::PhoneSync::Get();
  place.available = hub->view().kind == phone_sync::View::Kind::kOn;
  place.held = hub->move_hold();
  return place;
}

void AskTheVault(const std::string& action, const std::string& args, base::OnceCallback<void(std::string)> done) {
  // Never answered inside this call (the host relies on it).
  base::OnceCallback<void(std::string)> reply = base::BindPostTaskToCurrentDefault(std::move(done));
#if BUILDFLAG(IS_MAC)
  if (JoinedHere()) {
    auto split = base::SplitOnceCallback(std::move(reply));
    const bool posted = DesktopSyncJoin::Get()->PostToReplica<std::string>(
        base::BindOnce(
            [](std::string action, std::string args, SyncReplicaService* replica, base::FilePath) {
              return sync::AskReplicaForThemes(
                  [replica](const std::string& what, const std::string& with) { return replica->CallText(what, with); }, action, args);
            },
            action, args),
        std::move(split.first));
    if (!posted) std::move(split.second).Run(std::string());
    return;
  }
#endif
  phone_sync::PhoneSync::Get()->CallHub(action, args, std::move(reply));
}

class ThemeSync {
 public:
  static ThemeSync& Get() {
    static base::NoDestructor<ThemeSync> instance;
    return *instance;
  }

  void Start() {
    if (started_) return;
    started_ = true;
    const base::CommandLine* command_line = base::CommandLine::ForCurrentProcess();
    if (command_line->HasSwitch(kThemeSyncQaViewSwitch) && command_line->HasSwitch("user-data-dir")) {
      MakeUp(command_line->GetSwitchValueASCII(kThemeSyncQaViewSwitch));
      return;
    }
    ConfigService* config = ConfigService::Get();
    PrefService* local = g_browser_process->local_state();
    base::FilePath user_data;
    if (!config || !local || config->config_folder().empty() || !base::PathService::Get(chrome::DIR_USER_DATA, &user_data)) return;
    ThemeSyncHost::Options options;
    options.place = base::BindRepeating(&WhereThisComputerStands);
    options.call = base::BindRepeating(&AskTheVault);
    options.file_runner = config->file_runner();
    options.config_folder = config->config_folder();
    options.defaults_folder = config->defaults_folder();
    options.memory_file = user_data.AppendASCII(kMemoryFileName);
    // The watcher would see the write; asking at once does not depend on it.
    options.wrote_themes = base::BindRepeating([] {
      if (ConfigService* service = ConfigService::Get()) service->ReloadAll();
    });
    host_ = std::make_unique<ThemeSyncHost>(std::move(options));
    changes_ = host_->Subscribe(base::BindRepeating(&ThemeSync::Changed, base::Unretained(this)));
    prefs_.Init(local);
    // At once, also while a pass runs: the host remembers that sync was off.
    prefs_.Add(kSyncThemesPref, base::BindRepeating(&ThemeSync::Look, base::Unretained(this)));
    // The config folder's watcher: a theme saved, changed or removed is looked at now, not at the next poll.
    config_changes_ = config->Subscribe(base::BindRepeating(&ThemeSync::Look, base::Unretained(this)));
    on_terminating_ = browser_shutdown::AddAppTerminatingCallback(base::BindOnce(&ThemeSync::Stop, base::Unretained(this)));
    host_->Start();
  }

  ThemeSyncHost::View view() const { return host_ ? host_->view() : made_up_; }
  base::CallbackListSubscription Subscribe(base::RepeatingClosure callback) { return subscribers_.Add(std::move(callback)); }

  base::RepeatingClosure DeleteEverywhereAnswer() {
    if (host_) return host_->DeleteEverywhereAnswer();
    return base::BindRepeating(&ThemeSync::Answered, base::Unretained(this));
  }
  void BringBack() {
    if (host_) {
      host_->BringBack();
    } else {
      Answered();
    }
  }
  bool made_up() const { return !host_ && made_up_.on; }

 private:
  void Look() {
    if (host_) host_->Look();
  }

  void Stop() {
    prefs_.RemoveAll();
    config_changes_ = {};
    changes_ = {};
    host_.reset();
  }

  void Changed() {
    if (ConfigService* config = ConfigService::Get()) {
      const ThemeSyncHost::View& view = host_->view();
      std::optional<config::ThemeSyncReport> report;
      if (view.on) {
        report.emplace();
        for (const auto& [id, standing] : view.standings) {
          report->themes.push_back({id, standing.synced, standing.reason, sync::ThemeReasonText(standing.reason, id)});
        }
        report->deletion_waiting = view.ask_delete;
        report->problem = view.problem;
      }
      config->SetThemeSyncReport(std::move(report));
    }
    subscribers_.Notify();
  }

  void MakeUp(const std::string& spec) {
    made_up_.on = true;
    made_up_.available = true;
    for (const std::string& entry : base::SplitString(spec, ",", base::TRIM_WHITESPACE, base::SPLIT_WANT_NONEMPTY)) {
      const std::vector<std::string> parts = base::SplitString(entry, "=", base::TRIM_WHITESPACE, base::SPLIT_WANT_NONEMPTY);
      if (parts.size() != 2) continue;
      const bool synced = parts[1] == "synced";
      made_up_.standings[parts[0]] = sync::ThemeStanding{parts[0], synced, synced ? std::string() : parts[1]};
    }
    made_up_.ask_delete = sync::ThemesAwaitingDeletion(made_up_.standings);
  }

  void Answered() {
    made_up_.ask_delete.clear();
    subscribers_.Notify();
  }

  bool started_ = false;
  std::unique_ptr<ThemeSyncHost> host_;
  ThemeSyncHost::View made_up_;
  PrefChangeRegistrar prefs_;
  base::CallbackListSubscription changes_;
  base::CallbackListSubscription config_changes_;
  base::CallbackListSubscription on_terminating_;
  base::RepeatingClosureList subscribers_;
};

}  // namespace

void StartThemeSync() { ThemeSync::Get().Start(); }

ThemeSyncHost::View ThemeSyncState() { return ThemeSync::Get().view(); }

std::set<std::string> SyncedThemeIds() {
  std::set<std::string> ids;
  for (const auto& [id, standing] : ThemeSync::Get().view().standings) {
    if (standing.synced) ids.insert(id);
  }
  return ids;
}

std::u16string ThemeSyncUnavailableReason() {
  if (ThemeSync::Get().made_up()) return std::u16string();
  if (!MayWriteThemes()) return u"This copy of Crescent doesn’t change your config folder, so it can’t sync themes.";
  if (!WhereThisComputerStands().available) return u"To sync themes, turn on your personal Hub, or connect this computer to one.";
  return std::u16string();
}

base::CallbackListSubscription SubscribeThemeSync(base::RepeatingClosure callback) { return ThemeSync::Get().Subscribe(std::move(callback)); }

base::RepeatingClosure ThemeSyncDeleteEverywhereAnswer() { return ThemeSync::Get().DeleteEverywhereAnswer(); }
void ThemeSyncBringBack() { ThemeSync::Get().BringBack(); }

}  // namespace crescent
