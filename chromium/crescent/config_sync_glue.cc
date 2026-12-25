// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/config_sync_glue.h"

#include <functional>
#include <memory>
#include <utility>

#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/json/json_reader.h"
#include "base/task/bind_post_task.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "base/values.h"
#include "build/build_config.h"
#include "chrome/browser/browser_process.h"
#include "components/prefs/pref_service.h"
#include "crescent/config_link_prefs.h"
#include "crescent/config_service.h"
#include "crescent/config_sync_link.h"
#include "crescent/import_persistence.h"
#include "crescent/phone_sync.h"
#include "crescent/workspace_prefs.h"

#if BUILDFLAG(IS_MAC)
#include "crescent/desktop_sync_join.h"
#include "crescent/mac_sync.h"
#include "crescent/sync_replica_service.h"
#include <native/core/sync/entry_host.h>
#endif

namespace crescent {

namespace {

int PendingCount(const base::DictValue* core) {
  if (!core) return 0;
  if (const std::optional<int> as_int = core->FindInt("pending")) return *as_int;
  if (const std::optional<double> as_double = core->FindDouble("pending")) return static_cast<int>(*as_double);
  return 0;
}

// The Hub applies a command to its outbox at once, and the sync that follows can fail and leave it waiting. A flush is that sync, and only for the vault `args` names.
void DeliverHubFlush(std::string args, std::function<bool()> still_wanted, base::OnceCallback<void(std::string)> reply, std::string status_text) {
  const std::optional<base::DictValue> status = base::JSONReader::ReadDict(status_text, base::JSON_PARSE_RFC);
  if (!status || !status->FindBool("ok").value_or(false)) {
    std::move(reply).Run(std::move(status_text));
    return;
  }
  const std::optional<base::DictValue> pinned = base::JSONReader::ReadDict(args, base::JSON_PARSE_RFC);
  const std::string* named_vault = pinned ? pinned->FindString("vault") : nullptr;
  const std::string* open_vault = status->FindString("vault");
  if (named_vault && !named_vault->empty() && (!open_vault || *open_vault != *named_vault)) {
    std::move(reply).Run(R"({"ok":false,"error":"WRONG_VAULT"})");
    return;
  }
  if (PendingCount(status->FindDict("core")) <= 0) {
    std::move(reply).Run(R"({"ok":true})");
    return;
  }
  phone_sync::PhoneSync::Get()->CallHubWhile("sync", args, std::move(still_wanted), std::move(reply));
}

}  // namespace

#if BUILDFLAG(IS_MAC)
bool JoinedHere() { return mac_sync::MacSync::Get()->view().linked; }
#endif

bool MayWriteThemes() {
  const ConfigService* config = ConfigService::Get();
  return config && config->may_save_themes() && !config->config_folder().empty();
}

bool CustomizationsOn() {
#if BUILDFLAG(IS_WIN)
  return false;
#else
  const PrefService* local = g_browser_process ? g_browser_process->local_state() : nullptr;
  const ConfigService* config = ConfigService::Get();
  return local && local->GetBoolean(kSyncCustomizationsPref) && config && !config->persons_folder_elsewhere();
#endif
}

ThemeSyncHost::Place WhereThisComputerStands() {
  ThemeSyncHost::Place place;
  const PrefService* local = g_browser_process->local_state();
  place.on = local && local->GetBoolean(kSyncThemesPref);
  place.link_on = CustomizationsOn();
  if (!MayWriteThemes()) return place;
#if BUILDFLAG(IS_MAC)
  if (JoinedHere()) {
    const mac_sync::View joined = mac_sync::MacSync::Get()->view();
    place.available = true;
    place.held = !mac_sync::MacSync::Get()->RecordsCurrent();
    // The host holds the first pass after a Move until a pull that was asked after the owner was stored has finished (ThemeSyncHost::PlaceNow).
    place.joined = true;
    place.pull_started = joined.pull_started;
    return place;
  }
#endif
  // A Hub that is being turned off is not there: `kOn` is cleared only when its stop has finished, and a Move pressed meanwhile would make the stopping Hub the owner.
  phone_sync::PhoneSync* hub = phone_sync::PhoneSync::Get();
  ThemeSyncHost::Place here = ThemeSyncHost::HubPlace(place.on, hub->view().kind == phone_sync::View::Kind::kOn, hub->stopping(), hub->move_hold());
  here.link_on = place.link_on;
  return here;
}

// The party open now (native/core/sync/config_link.h): the account behind the vault a command would go to and, where it can be told at once, that vault. On a joined computer
// it is the open pairing's account and the vault of its replica as last seen, also while that pairing is not linked yet (its Hub does not answer): another account's pairing
// that is open is another party then too, and the vault is empty where it is not known. On the Hub computer it is the Hub's owner, and no vault (the Hub's own vault changes
// only with a move, which holds sync). The account is empty for a Hub with no account behind it and for the QA enrollment. The judgement asks whose vault would receive the data, not
// which Profile is signed in. Whatever this says, every command and records question also carries the vault it was planned for, which the Hub or replica checks itself.
sync::ConfigParty PartyNow() {
#if BUILDFLAG(IS_MAC)
  const DesktopSyncJoin* join = DesktopSyncJoin::Get();
  if (JoinedHere() || !join->open_account().empty()) return sync::ConfigParty{join->open_account(), join->view().vault};
#endif
  const PrefService* local = g_browser_process->local_state();
  return sync::ConfigParty{local ? local->GetString(kHubOwnerPref) : std::string(), std::string()};
}

namespace {

#if BUILDFLAG(IS_MAC)
constexpr char kNotWanted[] = R"({"ok":false,"error":"NOT_WANTED"})";  // sync::kEntryNotWanted, as the replica itself says it
#endif

// `still_wanted` (empty: always) is asked on the vault's own sequences.
void Ask(std::function<bool()> still_wanted, const std::string& action, const std::string& args, base::OnceCallback<void(std::string)> done) {
  // Never answered inside this call (the host relies on it).
  base::OnceCallback<void(std::string)> reply = base::BindPostTaskToCurrentDefault(std::move(done));
#if BUILDFLAG(IS_MAC)
  if (JoinedHere()) {
    auto split = base::SplitOnceCallback(std::move(reply));
    const bool posted = DesktopSyncJoin::Get()->PostToReplica<std::string>(
        base::BindOnce(
            [](std::string action, std::string args, std::function<bool()> still_wanted, SyncReplicaService* replica, base::FilePath) {
              auto given_up = [&still_wanted] { return still_wanted && !still_wanted(); };
              return sync::AskReplicaForEntries(
                  [&](const std::string& what, const std::string& with) { return given_up() ? std::string(kNotWanted) : replica->CallTextWhile(what, with, still_wanted); },
                  [&](const std::string& local, const std::string& remote) { return given_up() ? std::string(kNotWanted) : replica->LinkProfile(local, remote); }, action, args);
            },
            action, args, still_wanted),
        std::move(split.first));
    if (!posted) std::move(split.second).Run(std::string());
    return;
  }
#endif
  // A command the Hub accepted can still be waiting when the sync that followed it failed. The flush is that sync, after the vault named in `args` is checked.
  if (action == "flush") {
    phone_sync::PhoneSync::Get()->CallHubWhile("status", "{}", still_wanted, base::BindOnce(&DeliverHubFlush, args, still_wanted, std::move(reply)));
    return;
  }
  phone_sync::PhoneSync::Get()->CallHubWhile(action, args, std::move(still_wanted), std::move(reply));
}

}  // namespace

void AskTheVault(const std::string& action, const std::string& args, base::OnceCallback<void(std::string)> done) { Ask(nullptr, action, args, std::move(done)); }

#if !BUILDFLAG(IS_WIN)
void AskTheVaultWhile(std::function<bool()> still_wanted, const std::string& action, const std::string& args, base::OnceCallback<void(std::string)> done) {
  Ask(std::move(still_wanted), action, args, std::move(done));
}
#endif

// The Move's write of the owner (docs/plans/v0.2/sync-phase-1.md 3.1 and 5.1). Local State's commit says only that a write was tried, not that it worked, so the file is read back
// (as MacSync::SavePull does): `done(true)` only when it holds exactly the owner. Anything else (a store that did not start, a read-only one, a commit that failed, a file that
// reads back as something else) is `done(false)`, and nothing is put back: the host runs nothing on the in-memory value for the rest of this run, so what it reads as does not
// matter (design 4.2). The Move takes no theme in and sends none before this says true: an owner that stayed in memory only would read as the old one after a restart.
void WriteOwnerDurably(const base::FilePath& local_state_file, const sync::ConfigOwner& owner, base::OnceCallback<void(bool)> done) {
  PrefService* local = g_browser_process ? g_browser_process->local_state() : nullptr;
  if (!ConfigLinkMayBeWritten(local, owner)) {
    std::move(done).Run(false);
    return;
  }
  local->SetDict(kConfigSyncPref, ConfigLinkDict(owner));
  base::DictValue expected;
  expected.Set(kConfigSyncPref, ConfigLinkDict(owner));
  local->CommitPendingWrite(base::BindOnce(
      [](base::FilePath file, base::DictValue expected, base::OnceCallback<void(bool)> done) {
        base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::BLOCK_SHUTDOWN},
            base::BindOnce(&VerifyImportPreferences, std::move(file), std::move(expected)), std::move(done));
      },
      local_state_file, std::move(expected), std::move(done)));
}

ThemeSyncHost::Link BrowserConfigLink(const base::FilePath& local_state_file) {
  ThemeSyncHost::Link link;
  link.read = base::BindRepeating([] { return ReadConfigLink(g_browser_process->local_state()); });
  link.write = base::BindRepeating([](const sync::ConfigOwner& owner) { return WriteConfigLink(g_browser_process->local_state(), owner); });
  link.write_durable = base::BindRepeating(&WriteOwnerDurably, local_state_file);
  link.party = base::BindRepeating(&PartyNow);
  return link;
}

sync::DevIdentity ThisComputer() {
  sync::DevIdentity self;
#if BUILDFLAG(IS_MAC)
  self.os = "macos";
#elif BUILDFLAG(IS_WIN)
  self.os = "windows";
#else
  self.os = "linux";
#endif
  // The name the person set in Settings ("This computer's name"), not the system computer name. It is read once the share file has been read: until then the name is empty, which
  // cannot travel, so nothing is written from a guess. Blank is "Computer", and an email address is not written. A later change of the label is a new look (theme_sync_browser.cc).
  phone_sync::ShareStore* store = phone_sync::ShareStore::Get();
  store->EnsureLoaded();
  if (!store->loaded()) return self;
  self.name = ConfigSyncLink::RecordName(store->settings().name);
  return self;
}

std::set<std::string> SyncSwitchesOn() {
  std::set<std::string> on;
  const PrefService* local = g_browser_process ? g_browser_process->local_state() : nullptr;
  if (local && local->GetBoolean(kSyncThemesPref)) on.insert("themes");
  if (CustomizationsOn()) on.insert("customizations");
  return on;
}

}  // namespace crescent
