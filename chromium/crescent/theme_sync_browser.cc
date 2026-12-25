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
#include "base/values.h"
#include "base/time/time.h"
#include "build/build_config.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/lifetime/termination_notification.h"
#include "chrome/common/chrome_constants.h"
#include "chrome/common/chrome_paths.h"
#include "components/prefs/pref_change_registrar.h"
#include "components/prefs/pref_service.h"
#include "base/strings/utf_string_conversions.h"
#include "crescent/cloud_account.h"
#include "crescent/config_link_prefs.h"
#include "crescent/config_link_text.h"
#include "crescent/config_service.h"
#include "crescent/config_sync_glue.h"
#include "crescent/config_sync_link.h"
#include "crescent/phone_sync.h"
#include "crescent/workspace_prefs.h"

#if BUILDFLAG(IS_MAC)
#include "crescent/desktop_sync_join.h"
#include "crescent/mac_sync.h"
#endif
#if !BUILDFLAG(IS_WIN)
#include "crescent/entry_sync_host.h"
#endif

namespace crescent {

namespace {

constexpr char kMemoryFileName[] = "Crescent Theme Sync.json";
constexpr char kQaLinkPrefix[] = "@link=";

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
    // Safe mode leaves the folder unread. An empty folder here is that, or no folder at all: the host must not start, or a pass would treat the themes as deleted.
    if (!config || !local || config->safe_mode_on() || config->config_folder().empty() || !base::PathService::Get(chrome::DIR_USER_DATA, &user_data)) return;
    ThemeSyncHost::Options options;
    options.place = base::BindRepeating(&WhereThisComputerStands);
    options.call = base::BindRepeating(&AskTheVault);
    options.link = BrowserConfigLink(user_data.Append(chrome::kLocalStateFilename));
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
    // This computer's own record in the vault, and the list of the other computers (docs/plans/v0.2/sync-phase-1.md 3.4). It writes nothing but that one record.
    ConfigSyncLink::Options keeper;
    keeper.call = base::BindRepeating(&AskTheVault);
    keeper.place = base::BindRepeating([](ThemeSync* self) {
      ThemeSyncHost::Place place = WhereThisComputerStands();
      if (self->host_ && self->host_->HoldsForFreshPull(place)) place.held = true;
      return place;
    }, base::Unretained(this));
    keeper.read_link = base::BindRepeating([] { return ReadConfigLink(g_browser_process->local_state()); });
    keeper.party = base::BindRepeating(&PartyNow);
    keeper.switches = base::BindRepeating(&SyncSwitchesOn);
    keeper.identity = base::BindRepeating(&ThisComputer);
    keeper.move_blocked = base::BindRepeating([](ThemeSync* self) { return self->host_ && self->host_->MoveBlocks(); }, base::Unretained(this));
    link_ = std::make_unique<ConfigSyncLink>(std::move(keeper));
    devices_changes_ = link_->Subscribe(base::BindRepeating(&ThemeSync::Changed, base::Unretained(this)));
#if !BUILDFLAG(IS_WIN)
    EntrySyncHost::Options entries;
    entries.place = base::BindRepeating(&ThemeSync::EntryPlaceNow, base::Unretained(this));
    entries.call = base::BindRepeating(&AskTheVaultWhile);
    entries.config = base::BindRepeating(&ConfigService::Get);
    entries.local_state = local;
    entries.notes_file = user_data.AppendASCII(kEntryNotesFileName);
    entries_ = std::make_unique<EntrySyncHost>(std::move(entries));
    entry_changes_ = entries_->Subscribe(base::BindRepeating(&ThemeSync::Changed, base::Unretained(this)));
    // A move holds the Hub here (PhoneSync::SetMoveHold), or pauses the pairing of a joined computer (MacSync::PauseForMove), and both say so before they queue the freeze: what still waits in a
    // queue for the pass is not done then. So it is with the other reasons a place is held for: the Hub goes off, or this computer has not pulled lately.
    hub_changes_ = phone_sync::PhoneSync::Get()->Subscribe(base::BindRepeating(&EntrySyncHost::PlaceMayHaveChanged, base::Unretained(entries_.get())));
#if BUILDFLAG(IS_MAC)
    pairing_changes_ = mac_sync::MacSync::Get()->Subscribe(base::BindRepeating(&EntrySyncHost::PlaceMayHaveChanged, base::Unretained(entries_.get())));
#endif
#endif
    // The host tells only of a change, and its first view is the default one: with the switch off and a link stored (a restart, no Hub yet) nothing would ever be said, and
    // config-status.json would have no configSync although an owner is stored (5.4). Said once here.
    Changed();
    prefs_.Init(local);
    // At once, also while a pass runs: the host remembers that sync was off.
    prefs_.Add(kSyncThemesPref, base::BindRepeating(&ThemeSync::SwitchOrLinkChanged, base::Unretained(this)));
    prefs_.Add(kSyncCustomizationsPref, base::BindRepeating(&ThemeSync::SwitchOrLinkChanged, base::Unretained(this)));
    prefs_.Add(kConfigSyncPref, base::BindRepeating(&ThemeSync::SwitchOrLinkChanged, base::Unretained(this)));
    // The config folder's watcher: a theme saved, changed or removed is looked at now, not at the next poll.
    config_changes_ = config->Subscribe(base::BindRepeating(&ThemeSync::Look, base::Unretained(this)));
    // The party that is open can change at any moment (another account's pairing opens, the Hub's owner changes): the host looks at once, so that a visit by another party is
    // remembered and a pass under way for the first one stops writing.
    prefs_.Add(kHubOwnerPref, base::BindRepeating(&ThemeSync::PartyMayHaveChanged, base::Unretained(this)));
#if BUILDFLAG(IS_MAC)
    joined_changes_ = DesktopSyncJoin::Get()->Subscribe(base::BindRepeating(&ThemeSync::PartyMayHaveChanged, base::Unretained(this)));
#endif
    on_terminating_ = browser_shutdown::AddAppTerminatingCallback(base::BindOnce(&ThemeSync::Stop, base::Unretained(this)));
    // Before the first look, so a label that loads while that look runs is heard, and a later rename is a new look.
    share_changes_ = phone_sync::ShareStore::Get()->Subscribe(base::BindRepeating(&ThemeSync::ShareMayHaveChanged, base::Unretained(this)));
    host_->Start();
    link_->Start();
#if !BUILDFLAG(IS_WIN)
    entries_->Look();
#endif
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
#if !BUILDFLAG(IS_WIN)
  sync::EntryView entries() const { return entries_ ? entries_->view() : sync::EntryView(); }
  base::RepeatingClosure AnswerEntries(std::vector<sync::EntryShown> asked, bool use_here) {
    return entries_ ? entries_->AnswerTo(std::move(asked), use_here) : base::DoNothing();
  }
#endif
  void Move(const sync::ConfigParty& named, base::OnceCallback<void(ThemeSyncHost::MoveResult)> done) {
    // The made-up QA view writes nothing.
    if (!host_) {
      std::move(done).Run(ThemeSyncHost::MoveResult::kPartyChanged);
      return;
    }
    // Before the in-memory owner changes: a pass already asking the vault must not publish on the answer.
    if (link_) link_->Cancel();
    host_->MoveToParty(named, base::BindOnce(&ThemeSync::Moved, base::Unretained(this), std::move(done)));
    LookAtEntries();  // it stands still while the Move runs, and a write of its that is still queued is not made
  }
  ConfigLinkTextInput LinkText(const ThemeSyncHost::View& view, const std::string& profile_account_id) const {
    ConfigLinkTextInput input;
    input.state = view.link;
    input.newer = view.link_newer;
    input.party_has_account = !view.party_account.empty();
    input.move_unconfirmed = view.move_unconfirmed;
    input.themes = view.on;
    input.customizations = view.link_on;
    if (made_up()) {
      input.first = base::UTF8ToUTF16(made_up_first_);
      input.now = base::UTF8ToUTF16(made_up_now_);
      return input;
    }
    input.first = base::UTF8ToUTF16(cloud::CloudAccount::EmailOfSignedInAccount(view.owner_account));
    input.now = base::UTF8ToUTF16(cloud::CloudAccount::EmailOfSignedInAccount(view.party_account));
    input.profile_on_another_account = !profile_account_id.empty() && !view.owner_account.empty() && profile_account_id != view.owner_account;
    return input;
  }

 private:
  void Look() {
    if (host_) host_->Look();
    LookAtEntries();
  }

  void LookAtEntries() {
#if !BUILDFLAG(IS_WIN)
    if (entries_) entries_->Look();
#endif
  }

#if !BUILDFLAG(IS_WIN)
  // Entry sync judges the link itself, as stored now, and never writes it: ThemeSyncHost adopts, refreshes and moves it.
  sync::EntryPlace EntryPlaceNow() const {
    const ThemeSyncHost::Place here = WhereThisComputerStands();
    sync::EntryPlace place;
    place.on = here.link_on;
    place.available = here.available;
    place.held = here.held || !host_ || host_->HoldsForFreshPull(here) || host_->MoveBlocks();
    place.owner = ReadConfigLink(g_browser_process->local_state());
    place.party = PartyNow();
    return place;
  }
#endif

  void Moved(base::OnceCallback<void(ThemeSyncHost::MoveResult)> done, ThemeSyncHost::MoveResult result) {
    // Confirmed, refused or failed. A Move that is still blocking (the disk did not confirm it) leaves the keeper cancelled; every other ending starts it again.
    if (link_ && host_ && !host_->MoveBlocks()) link_->Look();
    LookAtEntries();
    std::move(done).Run(result);
  }

  // The switch or the stored link changed: the computer's record is looked at too (a change in the config folder is not its business).
  void SwitchOrLinkChanged() {
    Look();
    if (link_) link_->Look();
  }

  void PartyMayHaveChanged() {
    if (host_) host_->PartyMayHaveChanged();
    if (link_) link_->Look();
    LookAtEntries();
  }

  // The share file has been read, or the person renamed this computer: the record's name is looked at again.
  void ShareMayHaveChanged(phone_sync::ShareStore::Change change) {
    if (change == phone_sync::ShareStore::Change::kSaved || !link_) return;
    link_->Look();
  }

  void Stop() {
    prefs_.RemoveAll();
    config_changes_ = {};
    joined_changes_ = {};
    changes_ = {};
    devices_changes_ = {};
    share_changes_ = {};
#if !BUILDFLAG(IS_WIN)
    hub_changes_ = {};
    pairing_changes_ = {};
    entry_changes_ = {};
    entries_.reset();
#endif
    link_.reset();
    host_.reset();
  }

  // The state of the link as config-status.json names it (5.4): never an account or an email.
  static const char* LinkName(sync::ConfigLinkState state) {
    switch (state) {
      case sync::ConfigLinkState::kSame:
      case sync::ConfigLinkState::kSameNewVault:
        return "same";
      case sync::ConfigLinkState::kOther:
        return "other";
      case sync::ConfigLinkState::kUnknown:
        return "unknown";
      case sync::ConfigLinkState::kNoParty:
      case sync::ConfigLinkState::kUnlinked:
        return "none";
    }
    return "none";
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
        // Paused under another link: the note with no account named (config-status.json never holds an email or an account id).
        if (view.move_unconfirmed) {
          report->problem = base::UTF16ToUTF8(std::u16string(kConfigLinkMoveUnconfirmedNote));
        } else if (sync::ConfigLinkPauses(view.link)) {
          report->problem = base::UTF16ToUTF8(view.link == sync::ConfigLinkState::kUnknown && view.link_newer ? std::u16string(kConfigLinkNewerNote)
                                                                                                          : std::u16string(kConfigLinkDifferentHubNote));
        }
      }
      config->SetThemeSyncReport(std::move(report));
      ReportEntries(config);
      // Listed while a link is stored or a switch is on; the last judgement, or "none" when nothing has been judged (the switch is off, or no Hub answered).
      const PrefService* local = g_browser_process->local_state();
      const bool on = view.on || view.link_on;
      if (on || ReadConfigLink(local).kind != sync::ConfigOwnerRead::Kind::kAbsent) {
        config::ConfigSyncReport sync_report;
        sync_report.link = on ? LinkName(view.link) : "none";
        if (link_) {
          for (const auto& [id, record] : link_->devices()) {
            sync_report.devices.push_back(config::ConfigSyncReport::Device{id, record.os, ConfigSyncLink::RecordName(record.name), record.cfg, record.on});
          }
        }
        config->SetConfigSyncReport(std::move(sync_report));
      } else {
        config->SetConfigSyncReport(std::nullopt);
      }
    }
    subscribers_.Notify();
  }

  // config-status.json's entrySync: ids and reasons, no value, no account and no path (the files of EntryView::left are shown in Settings only).
  void ReportEntries(ConfigService* config) {
#if !BUILDFLAG(IS_WIN)
    if (!entries_) return;
    const sync::EntryView& view = entries_->view();
    std::optional<config::EntrySyncReport> report;
    if (view.on) {
      report.emplace();
      for (const sync::EntryShown& entry : view.entries) report->entries.push_back({sync::EntryStatusId(entry), entry.synced, entry.reason, sync::EntryReasonText(entry.reason, sync::EntryStatusId(entry))});
      for (const sync::EntryShown& entry : sync::EntriesAsked(view, sync::EntryStep::Question::kDiffers)) report->differs.push_back(sync::EntryStatusId(entry));
      for (const sync::EntryShown& entry : sync::EntriesAsked(view, sync::EntryStep::Question::kGone)) report->gone.push_back(sync::EntryStatusId(entry));
      for (const sync::EntryShown& entry : sync::EntriesAsked(view, sync::EntryStep::Question::kArrived)) report->arrived.push_back(sync::EntryStatusId(entry));
      report->problem = view.problem;
      const ThemeSyncHost::View& themes = host_->view();
      if (themes.move_unconfirmed || view.paused) {
        ConfigLinkTextInput paused;
        paused.themes = false;
        paused.customizations = true;
        paused.state = themes.link == sync::ConfigLinkState::kUnknown ? themes.link : sync::ConfigLinkState::kOther;
        paused.newer = themes.link_newer;
        paused.move_unconfirmed = themes.move_unconfirmed;
        report->problem = base::UTF16ToUTF8(ConfigLinkTextsFor(paused).note);
      }
    }
    config->SetEntrySyncReport(std::move(report));
#endif
  }

  void MakeUp(const std::string& spec) {
    made_up_.on = true;
    made_up_.available = true;
    for (const std::string& entry : base::SplitString(spec, ",", base::TRIM_WHITESPACE, base::SPLIT_WANT_NONEMPTY)) {
      if (entry.rfind(kQaLinkPrefix, 0) == 0) {
        MakeUpLink(entry.substr(sizeof(kQaLinkPrefix) - 1));
        continue;
      }
      const std::vector<std::string> parts = base::SplitString(entry, "=", base::TRIM_WHITESPACE, base::SPLIT_WANT_NONEMPTY);
      if (parts.size() != 2) continue;
      const bool synced = parts[1] == "synced";
      made_up_.standings[parts[0]] = sync::ThemeStanding{parts[0], synced, synced ? std::string() : parts[1]};
    }
    made_up_.ask_delete = sync::ThemesAwaitingDeletion(made_up_.standings);
  }

  // "other:<first>:<now>" or "unknown": the account link as a paused card shows it. The two emails are made up too (made_up_first_, made_up_now_); neither names a real account.
  void MakeUpLink(const std::string& what) {
    const std::vector<std::string> parts = base::SplitString(what, ":", base::KEEP_WHITESPACE, base::SPLIT_WANT_ALL);
    if (parts.empty()) return;
    if (parts[0] == "unknown") {
      made_up_.link = sync::ConfigLinkState::kUnknown;
      made_up_.link_newer = false;
    } else if (parts[0] == "other" && parts.size() == 3) {
      made_up_.link = sync::ConfigLinkState::kOther;
      made_up_first_ = parts[1];
      made_up_now_ = parts[2];
      made_up_.owner_account = "qa-first";
      made_up_.party_account = parts[2].empty() ? std::string() : std::string("qa-now");
    } else {
      return;
    }
    made_up_.party_vault = "qa-vault";
  }

  void Answered() {
    made_up_.ask_delete.clear();
    subscribers_.Notify();
  }

  bool started_ = false;
  std::unique_ptr<ThemeSyncHost> host_;
  std::unique_ptr<ConfigSyncLink> link_;  // this computer's record and the list of computers (config_sync_link.h)
#if !BUILDFLAG(IS_WIN)
  std::unique_ptr<EntrySyncHost> entries_;  // "Sync my customizations"
  base::CallbackListSubscription entry_changes_;
  base::CallbackListSubscription hub_changes_, pairing_changes_;  // the Hub here, and the sync of a joined computer
#endif
  ThemeSyncHost::View made_up_;
  std::string made_up_first_, made_up_now_;  // the QA view's emails
  PrefChangeRegistrar prefs_;
  base::CallbackListSubscription changes_;
  base::CallbackListSubscription devices_changes_;
  base::CallbackListSubscription config_changes_;
  base::CallbackListSubscription joined_changes_;  // the open pairing of a joined computer
  base::CallbackListSubscription share_changes_;   // the share file loading, and a change of this computer's name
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

#if !BUILDFLAG(IS_WIN)
sync::EntryView EntrySyncState() { return ThemeSync::Get().entries(); }

std::u16string EntrySyncUnavailableReason() {
  const ConfigService* config = ConfigService::Get();
  if (config && config->safe_mode_on()) return u"Crescent is in safe mode, so your customizations don’t sync.";
  if (!MayWriteThemes() || config->persons_folder_elsewhere()) return u"This copy of Crescent doesn’t change your config folder, so it can’t sync customizations.";
  if (!WhereThisComputerStands().available) return u"To sync customizations, turn on your personal Hub, or connect this computer to one.";
  return std::u16string();
}

base::RepeatingClosure EntrySyncAnswer(std::vector<sync::EntryShown> asked, bool use_here) { return ThemeSync::Get().AnswerEntries(std::move(asked), use_here); }
#endif

ConfigLinkTextInput ThemeSyncLinkText(const ThemeSyncHost::View& view, const std::string& profile_account_id) {
  return ThemeSync::Get().LinkText(view, profile_account_id);
}

void ThemeSyncMove(const sync::ConfigParty& named, base::OnceCallback<void(ThemeSyncHost::MoveResult)> done) { ThemeSync::Get().Move(named, std::move(done)); }

base::CallbackListSubscription SubscribeThemeSync(base::RepeatingClosure callback) { return ThemeSync::Get().Subscribe(std::move(callback)); }

base::RepeatingClosure ThemeSyncDeleteEverywhereAnswer() { return ThemeSync::Get().DeleteEverywhereAnswer(); }
void ThemeSyncBringBack() { ThemeSync::Get().BringBack(); }

}  // namespace crescent
