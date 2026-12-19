// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/look_sync_browser.h"

#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/no_destructor.h"
#include "base/task/bind_post_task.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "build/build_config.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/profiles/nuke_profile_directory_utils.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_attributes_entry.h"
#include "chrome/browser/profiles/profile_attributes_storage.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/tabs/vertical_tab_strip_state_controller.h"
#include "chrome/common/pref_names.h"
#include "components/prefs/pref_service.h"
#include "crescent/appearance.h"
#include "crescent/phone_sync.h"
#include "crescent/phone_sync_collect.h"
#include "crescent/phone_sync_collector.h"
#include "crescent/prism_views.h"
#include "crescent/profile_restoring.h"
#include "crescent/settings_icons.h"
#include "crescent/space_operations.h"
#include "crescent/themes.h"
#include "crescent/workspace_prefs.h"
#include "crescent/workspace_registry.h"

#include <native/core/sync/look_sync.h>
#include <native/core/sync/providers/openssl_crypto.h>

#if BUILDFLAG(IS_MAC)
#include "crescent/desktop_sync_join.h"
#include "crescent/mac_sync.h"
#include "crescent/sync_replica_service.h"
#endif

namespace crescent {

namespace {

constexpr base::TimeDelta kLookEvery = base::Seconds(5);
constexpr base::TimeDelta kAskAgain = base::Minutes(2);    // the vault is asked again without a reason
constexpr base::TimeDelta kAnswerWithin = base::Minutes(1);

struct Place {
  bool available = false;
  bool joined = false;
  bool held = false;   // a round is owed, or the Hub is being moved: looked at again later
  bool leads = false;  // the Hub computer, or the one that made the library (look_sync.h: PlanLooks)
  std::string library;
};

Place WhereThisComputerStands() {
  Place place;
#if BUILDFLAG(IS_MAC)
  if (mac_sync::MacSync::Get()->view().linked) {
    const auto replica = DesktopSyncJoin::Get()->view();
    place.available = !replica.vault.empty();
    place.joined = true;
    place.held = !mac_sync::MacSync::Get()->RecordsCurrent();
    place.leads = replica.hosted && replica.hosted_founder;
    place.library = replica.vault;
    return place;
  }
#endif
  phone_sync::PhoneSync* hub = phone_sync::PhoneSync::Get();
  place.available = hub->view().kind == phone_sync::View::Kind::kOn;
  place.held = hub->move_hold();
  place.leads = true;
  place.library = "hub";
  return place;
}

// The sync core's answer, or "" when it could not be asked. Never inside this call. A joined computer's command is queued in its replica and sent at once (nothing else sends one that has no
// snapshot behind it).
void AskTheVault([[maybe_unused]] bool joined, const std::string& action, const std::string& args, base::OnceCallback<void(std::string)> done) {
  base::OnceCallback<void(std::string)> reply = base::BindPostTaskToCurrentDefault(std::move(done));
#if BUILDFLAG(IS_MAC)
  if (joined) {
    auto split = base::SplitOnceCallback(std::move(reply));
    const bool posted = DesktopSyncJoin::Get()->PostToReplica<std::string>(
        base::BindOnce(
            [](std::string action, std::string args, SyncReplicaService* replica, base::FilePath) {
              std::string answer = replica->CallText(action, args);
              if (action == "command") replica->CallText("sync", "{}");
              return answer;
            },
            action, args),
        std::move(split.first));
    if (!posted) std::move(split.second).Run(std::string());
    return;
  }
#endif
  phone_sync::PhoneSync::Get()->CallHub(action, args, std::move(reply));
}

// A record's text, or "" for what cannot be one (a number with a fraction, a member name the format does not take).
std::string RecordText(base::DictValue value) {
  value.Set("v", static_cast<int>(sync::kLookRecordVersion));
  return sync::LookValueText(base::WriteJson(value).value_or(std::string()));
}

bool Chosen(const PrefService* prefs, const char* pref) { return prefs->FindPreference(pref) && prefs->GetUserPrefValue(pref); }

std::string ProfileLookText(const PrefService* prefs) {
  if (!ThemePrefsWritable(prefs) || (!Chosen(prefs, kThemePref) && !Chosen(prefs, kAppearanceModePref))) return std::string();
  const ThemeSettings settings = ReadThemeSettings(prefs);
  base::DictValue value;
  value.Set("theme", settings.theme.id);
  value.Set("options", ThemeSettingsToDict(settings));
  if (settings.theme.rules == Theme::kPrism) value.Set("mode", AppearanceModeName(settings.prism_mode));
  return RecordText(std::move(value));
}

std::string SpaceLookText(const base::DictValue& space) {
  base::DictValue value;
  if (const auto* look = space.FindDict("look"); look && !look->empty()) value.Set("look", look->Clone());
  for (const char* key : {"color", "color2"}) {
    if (const auto* colour = space.FindString(key); colour && IsSpaceColor(*colour)) value.Set(key, base::ToUpperASCII(*colour));
  }
  return value.empty() ? std::string() : RecordText(std::move(value));
}

std::string LayoutText(const PrefService* prefs, bool leads) {
  if (!prefs->FindPreference(prefs::kVerticalTabsEnabled) || (!leads && !Chosen(prefs, prefs::kVerticalTabsEnabled))) return std::string();
  return RecordText(base::DictValue().Set("tabs", prefs->GetBoolean(prefs::kVerticalTabsEnabled) ? "side" : "top"));
}

// The records are untrusted input: each of these uses what it can check and leaves the rest. False when nothing could be written.
bool UseProfileLook(Profile* profile, const base::DictValue& value) {
  PrefService* prefs = profile->GetPrefs();
  if (!ThemePrefsWritable(prefs)) return false;
  const auto* id = value.FindString("theme");
  const auto* options = value.FindDict("options");
  const auto* mode = value.FindString("mode");
  if (!id) {
    if (value.size() > (value.contains("v") ? 1u : 0u)) return false;  // (nothing but "v" takes a look off; a record with something else and no theme is one nobody here can read)
    prefs->ClearPref(kThemePref);
    prefs->ClearPref(kAppearanceModePref);
  } else {
    if (!ThemeChoiceKnown(*id, options)) return false;
    ThemeSettings settings = ThemeSettingsFromDict(ThemeRefFromStored(*id, options), options);
    settings.prism_mode = mode ? ParseAppearanceMode(*mode) : ReadAppearanceMode(prefs);
    if (!WriteThemeSettings(prefs, settings)) return false;
  }
  UpdateDockIcon(profile);
  return true;
}

bool UseSpaceLook(Profile* profile, const std::string& space, const base::DictValue& value) {
  PrefService* prefs = profile->GetPrefs();
  if (!HasWritableWorkspaceRegistry(prefs)) return false;
  base::DictValue registry = prefs->GetDict(kWorkspaceRegistryPref).Clone();
  base::DictValue look;
  if (value.contains("look") && !value.FindDict("look")) return false;
  if (const auto* given = value.FindDict("look")) {
    const std::optional<ThemeSettings> settings = SpaceLookSettings(value, ReadAppearanceMode(prefs));
    if (!settings) return false;  // a theme nobody here knows, and that does not say what it was
    look = given->Clone();
  }
  if (!SetSpaceLook(registry, space, look)) return false;
  for (base::Value& entry : *registry.FindList("spaces")) {
    base::DictValue& record = entry.GetDict();
    if (*record.FindString("id") != space) continue;
    for (const char* key : {"color", "color2"}) {
      const auto* colour = value.FindString(key);
      if (colour && IsSpaceColor(*colour)) record.Set(key, *colour);
      else if (!value.contains(key)) record.Remove(key);  // (one that is there and is no color changes nothing)
    }
  }
  if (!IsValidWorkspaceRegistry(registry)) return false;
  prefs->SetDict(kWorkspaceRegistryPref, std::move(registry));
  return true;
}

bool UseLayout(Profile* profile, const base::DictValue& value) {
  PrefService* prefs = profile->GetPrefs();
  const auto* pref = prefs->FindPreference(prefs::kVerticalTabsEnabled);
  const auto* tabs = value.FindString("tabs");
  if (!pref || !pref->IsUserModifiable() || !tabs || (*tabs != "side" && *tabs != "top")) return false;
  const bool side = *tabs == "side";
  if (prefs->GetBoolean(prefs::kVerticalTabsEnabled) != side) {
    std::vector<base::WeakPtr<BrowserWindowInterface>> windows;
    ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* window) {
      if (window->GetProfile() == profile && window->GetType() == BrowserWindowInterface::TYPE_NORMAL && !window->IsDeleteScheduled()) windows.push_back(window->GetWeakPtr());
      return true;
    });
    for (const auto& window : windows) {
      auto* controller = window ? tabs::VerticalTabStripStateController::From(window.get()) : nullptr;
      if (controller) controller->SetVerticalTabsEnabled(side);
    }
  }
  prefs->SetBoolean(prefs::kVerticalTabsEnabled, side);  // (chosen now, also where it is what a new Profile has anyway)
  return true;
}

// A look of this computer's, and where it is.
struct Local {
  base::WeakPtr<Profile> profile;
  std::string space;  // "" for a Profile's look or layout
};

class LookSync {
 public:
  static LookSync& Get() {
    static base::NoDestructor<LookSync> instance;
    return *instance;
  }

  void Start() {
    if (!timer_.IsRunning()) timer_.Start(FROM_HERE, kLookEvery, base::BindRepeating(&LookSync::Look, base::Unretained(this)));
  }
  void RoundApplied() {
    round_applied_ = true;
    Start();
  }

 private:
  friend class base::NoDestructor<LookSync>;
  LookSync() = default;

  // The Profiles that sync, as they are now: on the Hub computer all that are published, on a joined one the linked ones. One that is not open is looked at when it is.
  void Collect(const Place& place, std::vector<sync::LookItem>* items, std::map<std::string, Local>* where) {
    auto* manager = g_browser_process->profile_manager();
    if (!manager) return;
    sync::providers::OpenSslCrypto provider;
    const sync::Crypto crypto(provider.table());
    std::set<std::string> linked, left_out;
    const phone_sync::NodeIds* ids = nullptr;
#if BUILDFLAG(IS_MAC)
    if (place.joined) {
      linked = mac_sync::MacSync::Get()->LinkedFolders();
      ids = &mac_sync::MacSync::Get()->node_ids();
    }
#endif
    if (!place.joined) {
      left_out = phone_sync::PhoneSync::Get()->FoldersNotToRead();
      ids = &phone_sync::PhoneSync::Get()->node_ids();
    }
    for (Profile* profile : manager->GetLoadedProfiles()) {
      if (!profile || profile->IsOffTheRecord()) continue;
      const std::string folder = profile->GetPath().BaseName().AsUTF8Unsafe();
      if (place.joined ? !linked.contains(folder) : left_out.contains(folder)) continue;
      const auto* entry = manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(profile->GetPath());
      if (!entry || !phone_sync::ProfileMayBePublished(profile->IsRegularProfile(), ProfileIsRestoring(profile), IsProfileDirectoryMarkedForDeletion(profile->GetPath()), entry->IsEphemeral())) continue;
      PrefService* prefs = profile->GetPrefs();
      const std::string id = phone_sync::ProfileSyncIdIfAny(prefs);
      if (id.empty()) continue;
      const auto add = [&](std::string key, std::string text, std::string space, bool once) {
        (*where)[key] = {profile->GetWeakPtr(), std::move(space)};
        items->push_back({std::move(key), std::move(text), once});
      };
      if (ThemePrefsWritable(prefs)) add(sync::LookKey(crypto, id), ProfileLookText(prefs), std::string(), false);
      add(sync::LayoutKey(crypto, id), LayoutText(prefs, place.leads), std::string(), true);
      const base::DictValue& registry = prefs->GetDict(kWorkspaceRegistryPref);
      if (registry.empty() || !IsValidWorkspaceRegistry(registry)) continue;
      for (const base::Value& space : *registry.FindList("spaces")) {
        const std::string& raw = *space.GetDict().FindString("id");
        add(sync::LookKey(crypto, ids->HubId(id, raw)), SpaceLookText(space.GetDict()), raw, false);
      }
    }
  }

  void Look() {
    if (asking_) {
      if (base::TimeTicks::Now() - asked_at_ < kAnswerWithin) return;
      ++run_;  // (an answer that never came: a later one is not this pass's any more)
      asking_ = false;
    }
    if (!g_browser_process || g_browser_process->IsShuttingDown()) return;
    const Place place = WhereThisComputerStands();
    if (!place.available || place.held) return;
    std::vector<sync::LookItem> items;
    std::map<std::string, Local> where;
    Collect(place, &items, &where);
    std::map<std::string, std::string> now;
    for (const sync::LookItem& item : items) now[item.key] = item.mine;
    // A look the person is still changing (the theme editor) is sent once it has stayed the same from one look to the next.
    const bool settled = now == seen_;
    const bool news = now != asked_ || library_ != place.library || round_applied_ || base::TimeTicks::Now() - asked_at_ >= kAskAgain;
    seen_ = now;
    if (items.empty() || !news || (!settled && !round_applied_)) return;
    round_applied_ = !settled;  // (asked again once it is)
    library_ = place.library;
    if (settled) asked_ = std::move(now);
    asked_at_ = base::TimeTicks::Now();
    asking_ = true;
    AskTheVault(place.joined, "lookRecords", "{}", base::BindOnce(&LookSync::OnRecords, weak_.GetWeakPtr(), ++run_, place, settled));
  }

  void OnRecords(uint64_t run, Place place, bool settled, std::string answer) {
    if (run != run_) return;
    asking_ = false;
    sync::LookRecords records;
    const Place now = WhereThisComputerStands();
    if (!sync::ReadLookRecords(answer, &records) || !now.available || now.library != place.library || now.joined != place.joined) {
      round_applied_ = true;
      return;
    }
    std::vector<sync::LookItem> items;
    std::map<std::string, Local> where;
    Collect(now, &items, &where);  // (as they are now, not as they were when the vault was asked)
    sync::providers::OpenSslCrypto provider;
    const sync::Crypto crypto(provider.table());
    std::map<std::string, sync::LookMemory> memory = ReadMemory(now.library);
    const sync::LookPlan plan = sync::PlanLooks(crypto, items, records, memory, now.leads);
    bool remembered = false;
    for (const auto& [key, agreed] : plan.agreed) {
      memory[key] = agreed;
      remembered = true;
    }
    std::set<Profile*> changed;
    for (const sync::LookItem& item : plan.take) {
      const Local& local = where[item.key];
      Profile* profile = local.profile.get();
      if (!profile) continue;
      const std::optional<base::DictValue> value = base::JSONReader::ReadDict(item.mine.empty() ? "{}" : item.mine, base::JSON_PARSE_RFC);
      if (!value) continue;
      const bool used = item.once ? UseLayout(profile, *value) : local.space.empty() ? UseProfileLook(profile, *value) : UseSpaceLook(profile, local.space, *value);
      if (used && !item.once) changed.insert(profile);
      // Remembered also when it could not be used, so that it is not tried on every look: what this computer has now counts as its own answer to that record.
      const base::DictValue* space = local.space.empty() ? nullptr : FindSpace(profile->GetPrefs()->GetDict(kWorkspaceRegistryPref), local.space);
      const std::string mine = item.once ? LayoutText(profile->GetPrefs(), now.leads) : local.space.empty() ? ProfileLookText(profile->GetPrefs()) : space ? SpaceLookText(*space) : std::string();
      memory[item.key] = {sync::LookFingerprint(crypto, mine), sync::LookFingerprint(crypto, item.mine)};
      remembered = true;
    }
    if (remembered) WriteMemory(now.library, memory);
    for (Profile* profile : changed) ApplyCrescentTheme(profile);
    if (!settled || plan.send.empty()) return;
    std::map<std::string, std::string> prints;
    for (const sync::LookItem& item : plan.send) prints[item.key] = sync::LookFingerprint(crypto, item.mine);
    for (const sync::LookCommand& command : sync::LookCommands(plan.send)) {
      std::map<std::string, sync::LookMemory> sent;
      for (const std::string& key : command.keys) sent[key] = {prints[key], prints[key]};
      AskTheVault(now.joined, "command", command.args, base::BindOnce(&LookSync::OnSent, weak_.GetWeakPtr(), now.library, std::move(sent)));
    }
  }

  void OnSent(std::string library, std::map<std::string, sync::LookMemory> sent, std::string answer) {
    const std::optional<base::DictValue> parsed = base::JSONReader::ReadDict(answer, base::JSON_PARSE_RFC);
    if (!parsed || !parsed->FindBool("ok").value_or(false)) return;  // not taken: the next look plans it again
    std::map<std::string, sync::LookMemory> memory = ReadMemory(library);
    for (auto& [key, agreed] : sent) memory[key] = std::move(agreed);
    WriteMemory(library, memory);
  }

  static const base::DictValue* FindSpace(const base::DictValue& registry, const std::string& id) {
    const base::ListValue* spaces = registry.FindList("spaces");
    if (!spaces) return nullptr;
    for (const base::Value& space : *spaces) {
      const auto* raw = space.GetDict().FindString("id");
      if (raw && *raw == id) return &space.GetDict();
    }
    return nullptr;
  }

  static std::map<std::string, sync::LookMemory> ReadMemory(const std::string& library) {
    std::map<std::string, sync::LookMemory> memory;
    const base::DictValue* saved = g_browser_process->local_state()->GetDict(kLookSyncPref).FindDict(library);
    if (!saved) return memory;
    for (const auto [key, value] : *saved) {
      const base::ListValue* pair = value.GetIfList();
      if (pair && pair->size() == 2 && (*pair)[0].is_string() && (*pair)[1].is_string()) memory[key] = {(*pair)[0].GetString(), (*pair)[1].GetString()};
    }
    return memory;
  }
  static void WriteMemory(const std::string& library, const std::map<std::string, sync::LookMemory>& memory) {
    base::DictValue saved;
    for (const auto& [key, agreed] : memory) saved.Set(key, base::ListValue().Append(agreed.mine).Append(agreed.theirs));
    base::DictValue all = g_browser_process->local_state()->GetDict(kLookSyncPref).Clone();
    all.Set(library, std::move(saved));
    g_browser_process->local_state()->SetDict(kLookSyncPref, std::move(all));
  }

  base::RepeatingTimer timer_;
  bool round_applied_ = false;
  bool asking_ = false;
  uint64_t run_ = 0;
  base::TimeTicks asked_at_;
  std::string library_;
  std::map<std::string, std::string> seen_, asked_;  // key -> text: at the last look, and when the vault was last asked
  base::WeakPtrFactory<LookSync> weak_{this};
};

}  // namespace

void StartLookSync() { LookSync::Get().Start(); }
void LookSyncRoundApplied() { LookSync::Get().RoundApplied(); }

}  // namespace crescent
