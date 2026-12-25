// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/mods_service.h"

#include <algorithm>
#include <utility>

#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/one_shot_event.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/task_traits.h"
#include "base/task/thread_pool.h"
#include "chrome/browser/profiles/profile.h"
#include "components/keyed_service/content/browser_context_keyed_service_factory.h"
#include "components/pref_registry/pref_registry_syncable.h"
#include "components/user_prefs/user_prefs.h"
#include "crescent/config_service.h"
#if !BUILDFLAG(IS_WIN)
#include "crescent/mod_api_events.h"
#include <native/core/config/mod_api_refusals.h>
#endif
#if !BUILDFLAG(IS_WIN)
#include "crescent/mod_manifest_handler.h"
#include "crescent/mod_widgets_profile.h"
#endif
#include "crescent/staged_mod_policy.h"
#include "crescent/start_slot.h"
#include "extensions/browser/blocklist_extension_prefs.h"
#include "extensions/browser/blocklist_state.h"
#include "extensions/browser/disable_reason.h"
#include "extensions/browser/extension_prefs.h"
#include "extensions/browser/extension_prefs_factory.h"
#include "extensions/browser/extension_registrar.h"
#include "extensions/browser/extension_registrar_factory.h"
#include "extensions/browser/extension_registry_factory.h"
#include "extensions/browser/extension_system.h"
#include "extensions/browser/extension_system_provider.h"
#include "extensions/browser/management_policy.h"
#include "extensions/browser/extensions_browser_client.h"
#include "extensions/browser/uninstall_reason.h"
#include "extensions/browser/unloaded_extension_reason.h"
#include "extensions/browser/unpacked_installer.h"
#include "extensions/common/extension.h"
#include "extensions/common/manifest.h"
#include "extensions/common/permissions/api_permission.h"
#include "extensions/common/permissions/permission_set.h"
#include "extensions/common/url_pattern.h"

namespace crescent {

#if !BUILDFLAG(IS_WIN)

// What Chromium asks of every extension, where it acts: when it checks an install (before a preference is written), when it decides whether an extension must stay disabled
// (an install, a policy refresh, a developer-mode toggle, an enable, Chromium's start). For an extension that is not inside a staging folder the answer is always yes and nothing
// is decided here. For one that is, the answer is yes only when the engine has a live record that matches its actual id, its actual folder and the current generation, and the id
// is one this Profile installed (staged_mod_policy.h).
class ModsPolicyProvider : public extensions::ManagementPolicy::Provider {
 public:
  ModsPolicyProvider(const ModsService* service, base::FilePath profile_path) : service_(service), profile_path_(std::move(profile_path)) {}
  ModsPolicyProvider(const ModsPolicyProvider&) = delete;
  ModsPolicyProvider& operator=(const ModsPolicyProvider&) = delete;
  ~ModsPolicyProvider() override = default;

  std::string GetDebugPolicyProviderName() const override { return "Crescent mods"; }

  bool UserMayLoad(const extensions::Extension* extension, std::u16string* error) const override {
    if (Allows(extension)) return true;
    // Chromium's install check treats a refusal with no message as a mistake.
    if (error) *error = u"Crescent keeps this folder for its own mods, and this extension is not one it has turned on.";
    return false;
  }

  bool MustRemainDisabled(const extensions::Extension* extension, extensions::disable_reason::DisableReason* reason) const override {
    if (Allows(extension)) return false;
    if (reason) *reason = extensions::disable_reason::DISABLE_BLOCKED_BY_POLICY;
    return true;
  }

 private:
  bool Allows(const extensions::Extension* extension) const {
    if (!extension) return true;
    const ModsEngine* engine = service_->engine();
    return StagedModMayLoad(profile_path_, extension->path(), extension->id(), engine != nullptr && engine->IsInstalledByEngine(extension->id()));
  }

  raw_ptr<const ModsService> service_;
  base::FilePath profile_path_;
};

ModsService::ModsService(Profile* profile) : profile_(profile), registry_(extensions::ExtensionRegistry::Get(profile)), refusals_(std::make_unique<config::ModRefusalLog>()), action_limit_(std::make_unique<config::ModActionLimit>()), history_limit_(std::make_unique<config::ModActionLimit>()) {
  // Chromium loads the unpacked extensions it remembers while it starts; the engine looks at them once it is signalled that it has done so.
  extensions::ExtensionSystem::Get(profile_)->ready().Post(FROM_HERE, base::BindOnce(&ModsService::OnExtensionsReady, weak_factory_.GetWeakPtr()));
}

ModsService::~ModsService() = default;

// static
ModsService* ModsService::Get(Profile* profile) { return ModsServiceFactory::GetForProfile(profile); }

void ModsService::Shutdown() {
  if (ConfigService* config = ConfigService::Get(); config && engine_) config->SetModPanels(profile_->GetPath().BaseName().AsUTF8Unsafe(), {}, {});
  if (profile_) ForgetModStartPages(profile_->GetPath().AsUTF8Unsafe());
  mods_subscription_ = base::CallbackListSubscription();
  registry_observation_.Reset();
  api_events_.reset();
  if (provider_) {
    extensions::ManagementPolicy* policy = extensions::ExtensionSystem::Get(profile_)->management_policy();
    if (policy) policy->UnregisterProvider(provider_.get());
    provider_.reset();
  }
  engine_subscription_ = base::CallbackListSubscription();
  status_timer_.Stop();
  widgets_status_timer_.Stop();
  // A Profile that is unloaded runs no mod any more: its rows leave config-status.json.
  if (ConfigService* config = ConfigService::Get(); config && engine_) config->SetModStatuses(profile_->GetPath().BaseName().AsUTF8Unsafe(), {});
  engine_.reset();
}

void ModsService::OnExtensionsReady() {
  ConfigService* config = ConfigService::Get();
  if (!config || engine_) return;
  ModsEngineOptions options;
  options.config_folder = config->config_folder();
  options.profile_path = profile_->GetOriginalProfile()->GetPath();
  options.staging_root = profile_->GetPath().AppendASCII(config::kStagedModsFolderName);
  options.regular_profile = profile_->IsRegularProfile();
  options.safe_mode = config->safe_mode_on();
  const base::FilePath original_path = options.profile_path;
  engine_ = std::make_unique<ModsEngine>(std::move(options), profile_->GetPrefs(), this,
                                         base::ThreadPool::CreateSequencedTaskRunner({base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN}));
  // Before the engine loads anything: from here Chromium's own checks ask Crescent about every extension inside a staging folder.
  provider_ = std::make_unique<ModsPolicyProvider>(this, original_path);
  if (extensions::ManagementPolicy* policy = extensions::ExtensionSystem::Get(profile_)->management_policy()) policy->RegisterProvider(provider_.get());
  registry_observation_.Observe(registry_);
  api_events_ = std::make_unique<ModApiEvents>(profile_, engine_.get());
  engine_subscription_ = engine_->AddChangedCallback(base::BindRepeating(&ModsService::OnEngineChanged, base::Unretained(this)));
  if (ProfileWidgets* widgets = ProfileWidgets::For(profile_)) widgets_subscription_ = widgets->OnChanged(base::BindRepeating(&ModsService::WidgetsStatusLater, base::Unretained(this)));
  // layout.toml says which lines are placed.
  layout_subscription_ = config->Subscribe(base::BindRepeating(&ModsService::WidgetsStatusLater, base::Unretained(this)));
  refusals_->SetChangedCallback([service = weak_factory_.GetWeakPtr()] {
    if (service) service->StatusLater();
  });
  mods_subscription_ = config->SubscribeToMods(base::BindRepeating(&ModsService::OnModsChanged, base::Unretained(this)));
  // What Chromium loaded from its own memory of last time: turned off first where this run may not load mods at all, then everything is read.
  if (config->safe_mode_on() || !profile_->IsRegularProfile()) engine_->UnloadAll();
  engine_->Rescan();
}

void ModsService::PublishStartPages(const std::string& without) {
  if (!engine_ || !registry_) return;
  ModStartAddresses pages;
  for (const ModStatus& status : engine_->Statuses()) {
    if (!status.running || status.extension_id == without) continue;
    // What Chromium runs now says which file it is, not the folder, which may have changed since. A crashed or unloaded one is not among the enabled.
    const extensions::Extension* extension = registry_->enabled_extensions().GetByID(status.extension_id);
    if (!extension) continue;
    const std::string* path = extension->manifest()->FindStringPath("crescent.entries.start_page.path");
    if (path && !path->empty()) pages[status.id] = extension->GetResourceURL(*path).spec();
  }
  SetModStartPages(profile_->GetPath().AsUTF8Unsafe(), std::move(pages));
}

void ModsService::OnModsChanged() {
  if (engine_) engine_->Rescan();
}

namespace {
ModsService::PanelsChanged g_panels_changed = nullptr;
std::optional<base::TimeTicks> g_first_scan;
}  // namespace

void ModsService::SetPanelsChanged(PanelsChanged changed) { g_panels_changed = changed; }

std::optional<base::TimeTicks> ModsService::FirstScanAt() { return g_first_scan; }

base::CallbackListSubscription ModsService::SubscribeToChanges(base::RepeatingClosure changed) {
  return engine_ ? engine_->AddChangedCallback(std::move(changed)) : base::CallbackListSubscription();
}

// The config service is told at once which mods' panels and pages are on: a key or a menu row of one that was turned off stops with it.
void ModsService::OnEngineChanged() {
  StatusLater();
  PublishStartPages(std::string());
  if (!engine_->has_scan()) return;
  std::vector<std::string> panels;
  std::vector<std::string> pages;
  for (const ModStatus& status : engine_->Statuses()) {
    if (status.running && std::ranges::find(status.kinds, config::ModKind::kPage) != status.kinds.end()) pages.push_back(status.id);
    if (std::ranges::find(status.kinds, config::ModKind::kPanel) == status.kinds.end()) continue;
    if (!start_noted_ && status.on) on_at_start_.push_back(status.id);
    if (status.running) panels.push_back(status.id);
  }
  start_noted_ = true;
  if (!g_first_scan) g_first_scan = base::TimeTicks::Now();
  if (ConfigService* config = ConfigService::Get()) config->SetModPanels(profile_->GetPath().BaseName().AsUTF8Unsafe(), std::move(panels), std::move(pages));
  if (g_panels_changed) g_panels_changed(profile_);
}

void ModsService::StatusLater() {
  if (!engine_ || status_timer_.IsRunning()) return;
  status_timer_.Start(FROM_HERE, base::Seconds(1), base::BindOnce(&ModsService::PublishStatus, base::Unretained(this)));
}

void ModsService::WidgetsStatusLater() {
  if (!engine_ || widgets_status_timer_.IsRunning()) return;
  widgets_status_timer_.Start(FROM_HERE, base::Seconds(5), base::BindOnce(&ModsService::PublishStatus, base::Unretained(this)));
}

void ModsService::PublishStatus() {
  ConfigService* config = ConfigService::Get();
  if (!config || !engine_) return;
  std::vector<config::ModStatusEntry> entries = engine_->StatusEntries(profile_->GetPath().BaseName().AsUTF8Unsafe(), refusals_.get());
  // The lines of each mod that this Profile's sidebar shows now: those layout.toml places.
  ProfileWidgets* widgets = ProfileWidgets::IfExists(profile_);
  if (widgets && config->layout_resolved()) {
    for (config::ModStatusEntry& entry : entries) {
      for (const config::WidgetRow& row : config::PlacedWidgetRows(*config->layout_resolved(), widgets->source(), entry.id)) entry.widgets.push_back({row.widget_id, row.text, row.badge});
    }
  }
  // A widget address Chromium cannot open is a problem of its mod.
  for (const auto& extension : registry_->enabled_extensions()) {
    const extensions::ModManifestInfo* manifest = extensions::ModManifestInfo::Get(extension.get());
    if (!manifest || !engine_->IsInstalledByEngine(extension->id())) continue;
    for (config::ModStatusEntry& entry : entries) {
      if (entry.id != manifest->mod_id) continue;
      entry.problems.insert(entry.problems.end(), manifest->address_problems.begin(), manifest->address_problems.end());
    }
  }
  config->SetModStatuses(profile_->GetPath().BaseName().AsUTF8Unsafe(), std::move(entries));
}

// ---- ModsHost, on Chromium's extension system ----

// Why Chromium keeps an extension turned off, in words, from the reasons it recorded.
std::string ModsService::DisabledBecause(const std::string& extension_id) const {
  extensions::ExtensionPrefs* prefs = extensions::ExtensionPrefs::Get(profile_);
  if (!prefs) return std::string();
  std::string words;
  for (const extensions::disable_reason::DisableReason reason : prefs->GetDisableReasons(extension_id)) {
    std::string one;
    if (reason == extensions::disable_reason::DISABLE_BLOCKED_BY_POLICY) {
      one = "blocked by a policy";
    } else if (reason == extensions::disable_reason::DISABLE_UNSUPPORTED_DEVELOPER_EXTENSION) {
      one = "unpacked extensions need developer mode";
    } else if (reason == extensions::disable_reason::DISABLE_USER_ACTION) {
      one = "turned off in the extensions page";
    } else {
      one = "Chromium's reason " + base::NumberToString(static_cast<int>(reason));
    }
    words += (words.empty() ? "" : ", ") + one;
  }
  return words;
}

std::vector<std::string> ModsService::StoredGrants(const std::string& extension_id) {
  std::vector<std::string> out;
  extensions::ExtensionPrefs* prefs = extensions::ExtensionPrefs::Get(profile_);
  if (!prefs) return out;
  // The set Chromium intersects with the manifest when it activates the extension (PermissionsManager, the bounded desired permissions).
  const std::unique_ptr<extensions::PermissionSet> stored = prefs->GetDesiredActivePermissions(extension_id);
  if (!stored) return out;
  for (const extensions::APIPermission* api : stored->apis()) out.emplace_back(api->name());
  for (const URLPattern& pattern : stored->explicit_hosts()) out.push_back(pattern.GetAsString());
  return out;
}

ModsHost::Installed ModsService::Find(const std::string& extension_id) {
  Installed installed;
  const extensions::Extension* extension = registry_ ? registry_->GetInstalledExtension(extension_id) : nullptr;
  if (extension) {
    installed.present = true;
    installed.enabled = registry_->enabled_extensions().Contains(extension_id);
    installed.path = extension->path();
    if (!installed.enabled) installed.refusal = DisabledBecause(extension_id);
  }
  // Known to Chromium for this Profile in any way: registered in any state, remembered in its extension preferences, or on a blocklist.
  installed.known = installed.present;
  if (!installed.known) {
    extensions::ExtensionPrefs* prefs = extensions::ExtensionPrefs::Get(profile_);
    installed.known = prefs != nullptr && (prefs->HasPrefForExtension(extension_id) ||
                                           extensions::blocklist_prefs::GetExtensionBlocklistState(extension_id, prefs) != extensions::BitMapBlocklistState::NOT_BLOCKLISTED);
  }
  return installed;
}

void ModsService::Load(const base::FilePath& path, LoadDone done) {
  scoped_refptr<extensions::UnpackedInstaller> installer = extensions::UnpackedInstaller::Create(profile_);
  // A mod reads no files of the person's, runs in no Private window, and never opens an error dialog: it is told to the person in Crescent's own window.
  installer->set_allow_file_access(false);
  installer->set_allow_incognito_access(false);
  installer->set_be_noisy_on_failure(false);
  installer->set_completion_callback(base::BindOnce(&ModsService::OnInstallerDone, weak_factory_.GetWeakPtr(), std::move(done)));
  installer->Load(path);
}

void ModsService::OnInstallerDone(LoadDone done, const extensions::Extension* extension, const base::FilePath&, const std::u16string& error) {
  std::move(done).Run(extension ? extension->id() : std::string(), base::UTF16ToUTF8(error));
}

void ModsService::Enable(const std::string& extension_id) { extensions::ExtensionRegistrar::Get(profile_)->EnableExtension(extension_id); }

void ModsService::Disable(const std::string& extension_id) {
  extensions::ExtensionRegistrar::Get(profile_)->DisableExtension(extension_id, {extensions::disable_reason::DISABLE_USER_ACTION});
}

void ModsService::Uninstall(const std::string& extension_id) {
  std::u16string error;
  extensions::ExtensionRegistrar::Get(profile_)->UninstallExtension(extension_id, extensions::UNINSTALL_REASON_INTERNAL_MANAGEMENT, &error);
}

// ---- What happens in Chromium's registry ----

void ModsService::OnExtensionLoaded(content::BrowserContext*, const extensions::Extension* extension) {
  if (engine_) engine_->OnExtensionEvent(config::OutsideEvent::kLoaded, extension->id(), extension->path());
  // After the engine has been told: what the events judge a mod by is what the engine knows.
  if (api_events_) api_events_->OnModsChanged();
  PublishStartPages(std::string());
}

void ModsService::OnExtensionUnloaded(content::BrowserContext*, const extensions::Extension* extension, extensions::UnloadedExtensionReason reason) {
  // Every reason: off, changed (the new one is loaded after) or removed.
  if (api_events_) api_events_->OnModGone(*extension);
  if (!engine_) return;
  // Off, crashed or being replaced: its start page is not one to open. A Profile that is going is forgotten as a whole (Shutdown).
  if (reason != extensions::UnloadedExtensionReason::PROFILE_SHUTDOWN) PublishStartPages(extension->id());
  // Only what a person (or Chromium acting for one) did: a profile that is shutting down, a crash or an update says nothing of whether the mod is wanted.
  if (reason == extensions::UnloadedExtensionReason::DISABLE) {
    engine_->OnExtensionEvent(config::OutsideEvent::kDisabled, extension->id(), extension->path());
  } else if (reason == extensions::UnloadedExtensionReason::UNINSTALL) {
    engine_->OnExtensionEvent(config::OutsideEvent::kUninstalled, extension->id(), extension->path());
  }
}

void ModsService::OnExtensionEnabled(content::BrowserContext*, const extensions::Extension* extension) {
  if (engine_) engine_->OnExtensionEvent(config::OutsideEvent::kEnabled, extension->id(), extension->path());
  // After the engine has been told: what the events judge a mod by is what the engine knows.
  if (api_events_) api_events_->OnModsChanged();
}

void ModsService::OnExtensionReloaded(content::BrowserContext*, const extensions::Extension* extension) {
  if (engine_) engine_->OnExtensionEvent(config::OutsideEvent::kReloaded, extension->id(), extension->path());
}

void ModsService::OnExtensionUninstalled(content::BrowserContext*, const extensions::Extension* extension, extensions::UninstallReason) {
  if (engine_) engine_->OnExtensionEvent(config::OutsideEvent::kUninstalled, extension->id(), extension->path());
}

void ModsService::OnShutdown(extensions::ExtensionRegistry*) { registry_observation_.Reset(); }

#endif  // !BUILDFLAG(IS_WIN)

// ---- The factory ----

// static
ModsService* ModsServiceFactory::GetForProfile([[maybe_unused]] Profile* profile) {
#if !BUILDFLAG(IS_WIN)
  return static_cast<ModsService*>(GetInstance()->GetServiceForBrowserContext(profile, /*create=*/true));
#else
  return nullptr;
#endif
}

// static
ModsServiceFactory* ModsServiceFactory::GetInstance() {
  static base::NoDestructor<ModsServiceFactory> instance;
  return instance.get();
}

ModsServiceFactory::ModsServiceFactory() : ProfileKeyedServiceFactory("ModsService") {
  // Regular Profiles only (the default selection): a Private window, a Guest session and the system Profile get no service, so they never load a mod.
  DependsOn(extensions::ExtensionPrefsFactory::GetInstance());
  DependsOn(extensions::ExtensionRegistryFactory::GetInstance());
  DependsOn(extensions::ExtensionRegistrarFactory::GetInstance());
  DependsOn(extensions::ExtensionsBrowserClient::Get()->GetExtensionSystemFactory());
}

ModsServiceFactory::~ModsServiceFactory() = default;

std::unique_ptr<KeyedService> ModsServiceFactory::BuildServiceInstanceForBrowserContext([[maybe_unused]] content::BrowserContext* context) const {
#if !BUILDFLAG(IS_WIN)
  Profile* profile = Profile::FromBrowserContext(context);
  if (!profile->IsRegularProfile()) return nullptr;
  return std::make_unique<ModsService>(profile);
#else
  return nullptr;
#endif
}

bool ModsServiceFactory::ServiceIsCreatedWithBrowserContext() const { return true; }

bool ModsServiceFactory::ServiceIsNULLWhileTesting() const { return true; }

void ModsServiceFactory::RegisterProfilePrefs([[maybe_unused]] user_prefs::PrefRegistrySyncable* registry) {
#if !BUILDFLAG(IS_WIN)
  RegisterModsPrefs(registry);
#endif
}

}  // namespace crescent
