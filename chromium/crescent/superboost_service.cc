// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/superboost_service.h"

#include <optional>
#include <set>
#include <utility>

#include "base/functional/bind.h"
#include "base/one_shot_event.h"
#include "build/build_config.h"
#include "base/task/task_traits.h"
#include "base/task/thread_pool.h"
#include "base/values.h"
#include "chrome/browser/profiles/profile.h"
#include "components/keyed_service/content/browser_context_keyed_service_factory.h"
#include "components/pref_registry/pref_registry_syncable.h"
#include "components/prefs/pref_service.h"
#include "components/prefs/scoped_user_pref_update.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_entry.h"
#include "content/public/browser/page.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "crescent/config_service.h"
#include "crescent/superboost_read.h"
#include "extensions/browser/extension_registry_factory.h"
#include "extensions/browser/extension_system.h"
#include "extensions/browser/extension_system_provider.h"
#include "extensions/browser/extension_user_script_loader.h"
#include "extensions/browser/extensions_browser_client.h"
#include "extensions/browser/user_script_manager.h"
#include "extensions/browser/user_script_world_configuration_manager.h"
#include "extensions/common/extension.h"
#include "extensions/common/mojom/renderer.mojom.h"
#include "url/gurl.h"

namespace crescent {
namespace {

// The Scripts switch: by boost id, {"key": the approved config::BoostScriptsKey, "hash": the SHA-256 of the approved script.js}. Local to this Profile; not synced.
constexpr char kScriptsPref[] = "crescent.superboost.scripts";
// The policy of a boost's world: no inline script, no eval, nothing but what Chromium injects.
constexpr char kWorldPolicy[] = "script-src 'self'; object-src 'none'";

}  // namespace

// The engine's loader, on Chromium's: each call looks the extension's loader up again, so nothing here points at an object that Chromium may free when the extension
// unloads (UserScriptManager destroys the loader then, before this service hears of it).
class SuperBoostService::LoaderAdapter : public SuperBoostLoader {
 public:
  explicit LoaderAdapter(Profile* profile) : profile_(profile) {}
  LoaderAdapter(const LoaderAdapter&) = delete;
  LoaderAdapter& operator=(const LoaderAdapter&) = delete;
  ~LoaderAdapter() override = default;

  void Replace(extensions::UserScriptList scripts, std::set<std::string> ids, Done done) override {
    extensions::ExtensionUserScriptLoader* loader = Loader();
    if (!loader) {
      std::move(done).Run(false);
      return;
    }
    // Not persistent: no id is in the second set, so nothing is stored for the next start; the folders are the truth.
    loader->UpdateDynamicScripts(std::move(scripts), std::move(ids), /*persistent_script_ids=*/{}, base::BindOnce(&LoaderAdapter::Finished, std::move(done)));
  }

  void Remove(std::set<std::string> ids, Done done) override {
    extensions::ExtensionUserScriptLoader* loader = Loader();
    if (!loader) {
      std::move(done).Run(false);
      return;
    }
    loader->RemoveDynamicScripts(ids, base::BindOnce(&LoaderAdapter::Finished, std::move(done)));
  }

  void ConfigureWorlds(const std::set<std::string>& world_ids) override {
    const extensions::Extension* extension = extensions::ExtensionRegistry::Get(profile_)->enabled_extensions().GetByID(kSuperBoostExtensionId);
    if (!extension) return;
    extensions::UserScriptWorldConfigurationManager* manager = extensions::UserScriptWorldConfigurationManager::Get(profile_);
    for (const auto& info : manager->GetAllUserScriptWorlds(extension->id())) {
      if (info->world_id && !world_ids.contains(*info->world_id)) manager->ClearUserScriptWorldInfo(*extension, info->world_id);
    }
    // The default world, where Chromium puts what it has no world of its own for: it can send nothing.
    manager->SetUserScriptWorldInfo(*extension, extensions::mojom::UserScriptWorldInfo::New(extension->id(), std::nullopt, kWorldPolicy, /*enable_messaging=*/false));
    for (const std::string& id : world_ids) {
      manager->SetUserScriptWorldInfo(*extension, extensions::mojom::UserScriptWorldInfo::New(extension->id(), id, kWorldPolicy, /*enable_messaging=*/true));
    }
  }

 private:
  static void Finished(Done done, const std::optional<std::string>& error) { std::move(done).Run(!error.has_value()); }

  extensions::ExtensionUserScriptLoader* Loader() {
    if (!extensions::ExtensionRegistry::Get(profile_)->enabled_extensions().GetByID(kSuperBoostExtensionId)) return nullptr;
    extensions::UserScriptManager* manager = extensions::ExtensionSystem::Get(profile_)->user_script_manager();
    return manager ? manager->GetUserScriptLoaderForExtension(kSuperBoostExtensionId) : nullptr;
  }

  raw_ptr<Profile> profile_;
};

SuperBoostService::SuperBoostService(Profile* profile) : profile_(profile), registry_(extensions::ExtensionRegistry::Get(profile)) {
  // The folder is the config folder's (empty in safe mode: then there is nothing to read). The engine is here from the start, so that tabs can ask it before the extension
  // system is ready; it reads once that is.
  ConfigService* config = ConfigService::Get();
  engine_ = std::make_unique<SuperBoostEngine>(config ? config->config_folder() : base::FilePath(), SuperBoostOs(),
                                               base::ThreadPool::CreateSequencedTaskRunner({base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN}),
                                               config ? config->home_folder() : base::FilePath());
  engine_->SetRevokedCallback(base::BindRepeating(&SuperBoostService::ForgetScripts, base::Unretained(this)));
  prefs_.Init(profile_->GetPrefs());
  prefs_.Add(kScriptsPref, base::BindRepeating(&SuperBoostService::PushScriptGate, base::Unretained(this)));
  PushScriptGate();
  extensions::ExtensionSystem::Get(profile_)->ready().Post(FROM_HERE, base::BindOnce(&SuperBoostService::OnExtensionsReady, weak_factory_.GetWeakPtr()));
}

SuperBoostService::~SuperBoostService() = default;

// static
SuperBoostService* SuperBoostService::Get(Profile* profile) { return SuperBoostServiceFactory::GetForProfile(profile); }

void SuperBoostService::Shutdown() {
  prefs_.RemoveAll();
  config_subscription_ = base::CallbackListSubscription();
  registry_observation_.Reset();
  // The pages are told when the engine lets go, and are to find the extension gone.
  const std::unique_ptr<LoaderAdapter> gone = std::move(loader_);
  if (engine_) engine_->SetLoader(nullptr);
  engine_.reset();
}

void SuperBoostService::OnExtensionsReady() {
  if (!engine_) return;
  registry_observation_.Observe(registry_);
  if (ConfigService* config = ConfigService::Get()) {
    config_subscription_ = config->SubscribeToSuperBoosts(base::BindRepeating(&SuperBoostEngine::Rescan, base::Unretained(engine_.get())));
  }
  engine_->Rescan();
  // The extension may have loaded before the extension system said it was ready.
  if (registry_->enabled_extensions().Contains(kSuperBoostExtensionId)) Attach();
}

void SuperBoostService::PushScriptGate() {
  if (!engine_) return;
  SuperBoostScriptGate gate;
  const ConfigService* config = ConfigService::Get();
  // With no config service there is nothing to say it is not safe mode: nothing runs.
  gate.safe_mode = !config || config->safe_mode_on();
  gate.unsupported = BUILDFLAG(IS_WIN);
  for (const auto [id, value] : profile_->GetPrefs()->GetDict(kScriptsPref)) {
    const base::DictValue* record = value.GetIfDict();
    const std::string* key = record ? record->FindString("key") : nullptr;
    const std::string* hash = record ? record->FindString("hash") : nullptr;
    if (key && hash) gate.approvals[id] = SuperBoostScriptApproval{*key, *hash};
  }
  engine_->SetScriptGate(std::move(gate));
}

namespace {

void WriteApproval(PrefService* prefs, const std::string& id, const SuperBoostScriptApproval& approval) {
  base::DictValue record;
  record.Set("key", approval.key);
  record.Set("hash", approval.hash);
  ScopedDictPrefUpdate update(prefs, kScriptsPref);
  update->Set(id, std::move(record));
}

}  // namespace

bool SuperBoostService::SetScriptsOn(const std::string& id, bool on, const std::string& seen) {
  if (!engine_) return false;
  if (!on) {
    ++off_marks_[id];
    ScopedDictPrefUpdate update(profile_->GetPrefs(), kScriptsPref);
    update->Remove(id);
    return true;
  }
  const std::shared_ptr<const SuperBoostSnapshot> snapshot = engine_->snapshot();
  const SuperBoostEntry* entry = snapshot->Find(id);
  if (!entry || seen.empty() || SuperBoostScriptSeen(*entry) != seen || !SuperBoostScriptBlock(*entry, engine_->script_gate()).empty()) return false;
  WriteApproval(profile_->GetPrefs(), id, *SuperBoostApprovalFor(*entry));
  return true;
}

void SuperBoostService::ForgetScripts(const std::vector<std::string>& ids) {
  ScopedDictPrefUpdate update(profile_->GetPrefs(), kScriptsPref);
  for (const std::string& id : ids) update->Remove(id);
}

int SuperBoostService::ScriptsOffMark(const std::string& id) const {
  const auto found = off_marks_.find(id);
  return found == off_marks_.end() ? 0 : found->second;
}

bool SuperBoostService::WorldIsOld(const std::string& world_id) const {
  return engine_ && SuperBoostWorldIsOld(*engine_->snapshot(), engine_->script_gate(), world_id);
}

void SuperBoostService::ApproveScriptsFromElsewhere(const std::string& id, const std::optional<std::string>& toml, const std::optional<std::string>& script, int off_mark) {
  if (off_mark != ScriptsOffMark(id)) return;
  const std::optional<SuperBoostScriptApproval> approval = SuperBoostApprovalFromFiles(id, toml, script, SuperBoostOs(), &SuperBoostIsPublicSuffix);
  if (approval) WriteApproval(profile_->GetPrefs(), id, *approval);
}

std::optional<std::vector<std::string>> SuperBoostService::PermissionsFor(content::RenderFrameHost* frame, const std::string& world_id) {
  content::WebContents* contents = frame ? content::WebContents::FromRenderFrameHost(frame) : nullptr;
  if (!engine_ || !contents || contents->GetBrowserContext() != profile_ || !SuperBoostScriptMayAct(contents, frame)) return std::nullopt;
  const GURL& url = frame->GetLastCommittedURL();
  return SuperBoostPermissionsAt(*engine_->snapshot(), engine_->script_gate(), world_id, url.scheme(), url.host(), url.PathForRequest(),
                                 frame == contents->GetPrimaryMainFrame());
}

std::vector<SuperBoostCommandRow> SuperBoostService::CommandsFor(content::WebContents* contents) {
  if (!engine_ || !contents || contents->GetBrowserContext() != profile_) return {};
  content::RenderFrameHost* main = contents->GetPrimaryMainFrame();
  if (!SuperBoostMayAct(contents, main)) return {};
  const GURL& url = main->GetLastCommittedURL();
  return SuperBoostCommandsAt(*engine_->snapshot(), engine_->script_gate(), url.scheme(), url.host(), url.PathForRequest());
}

void SuperBoostService::Attach() {
  if (!engine_ || loader_) return;
  extensions::UserScriptManager* manager = extensions::ExtensionSystem::Get(profile_)->user_script_manager();
  if (!manager) return;
  // A component extension has no page to turn its user-scripts switch on, and Chromium keeps the switch off until someone does: the browser does it, once, here.
  manager->SetUserScriptPrefEnabled(kSuperBoostExtensionId, true);
  loader_ = std::make_unique<LoaderAdapter>(profile_);
  engine_->SetLoader(loader_.get());
}

void SuperBoostService::Detach() {
  // The pages are told when the engine lets go, and are to find the extension gone.
  const std::unique_ptr<LoaderAdapter> gone = std::move(loader_);
  if (engine_) engine_->SetLoader(nullptr);
}

void SuperBoostService::OnExtensionLoaded(content::BrowserContext*, const extensions::Extension* extension) {
  if (extension->id() == kSuperBoostExtensionId) Attach();
}

void SuperBoostService::OnExtensionUnloaded(content::BrowserContext*, const extensions::Extension* extension, extensions::UnloadedExtensionReason) {
  if (extension->id() == kSuperBoostExtensionId) Detach();
}

void SuperBoostService::OnShutdown(extensions::ExtensionRegistry*) { registry_observation_.Reset(); }

// ---- The factory ----

// static
SuperBoostService* SuperBoostServiceFactory::GetForProfile(Profile* profile) {
  return static_cast<SuperBoostService*>(GetInstance()->GetServiceForBrowserContext(profile, /*create=*/true));
}

// static
SuperBoostServiceFactory* SuperBoostServiceFactory::GetInstance() {
  static base::NoDestructor<SuperBoostServiceFactory> instance;
  return instance.get();
}

SuperBoostServiceFactory::SuperBoostServiceFactory() : ProfileKeyedServiceFactory("SuperBoostService") {
  // Regular Profiles only (the default selection): a Private window, a Guest session and the system Profile get no service.
  DependsOn(extensions::ExtensionRegistryFactory::GetInstance());
  DependsOn(extensions::ExtensionsBrowserClient::Get()->GetExtensionSystemFactory());
  DependsOn(&extensions::UserScriptWorldConfigurationManager::GetFactory());
}

SuperBoostServiceFactory::~SuperBoostServiceFactory() = default;

void SuperBoostServiceFactory::RegisterProfilePrefs(user_prefs::PrefRegistrySyncable* registry) { registry->RegisterDictionaryPref(kScriptsPref); }

std::unique_ptr<KeyedService> SuperBoostServiceFactory::BuildServiceInstanceForBrowserContext(content::BrowserContext* context) const {
  Profile* profile = Profile::FromBrowserContext(context);
  if (!profile->IsRegularProfile()) return nullptr;
  return std::make_unique<SuperBoostService>(profile);
}

bool SuperBoostServiceFactory::ServiceIsCreatedWithBrowserContext() const { return true; }

bool SuperBoostServiceFactory::ServiceIsNULLWhileTesting() const { return true; }

bool SuperBoostMayAct(content::WebContents* contents, content::RenderFrameHost* frame) {
  if (!contents || !frame) return false;
  Profile* profile = Profile::FromBrowserContext(contents->GetBrowserContext());
  if (!profile || !profile->IsRegularProfile()) return false;
  if (!frame->IsActive() || !frame->GetPage().IsPrimary() || frame->IsNestedWithinFencedFrame() || !frame->IsRenderFrameLive()) return false;
  content::RenderFrameHost* main = contents->GetPrimaryMainFrame();
  if (!main) return false;
  content::NavigationEntry* entry = contents->GetController().GetLastCommittedEntry();
  const GURL& url = frame->GetLastCommittedURL();
  return SuperBoostDocumentEligible(url.scheme(), url.host(), contents->GetContentsMimeType(), frame->IsErrorDocument() || main->IsErrorDocument(),
                                    entry && entry->IsViewSourceMode());
}

bool SuperBoostScriptMayAct(content::WebContents* contents, content::RenderFrameHost* frame) {
  if (!contents || !frame) return false;
  if (frame == contents->GetPrimaryMainFrame()) return SuperBoostMayAct(contents, frame);
  Profile* profile = Profile::FromBrowserContext(contents->GetBrowserContext());
  if (!profile || !profile->IsRegularProfile()) return false;
  if (!frame->IsActive() || !frame->GetPage().IsPrimary() || frame->IsNestedWithinFencedFrame() || !frame->IsRenderFrameLive()) return false;
  const GURL& url = frame->GetLastCommittedURL();
  return SuperBoostDocumentEligible(url.scheme(), url.host(), "text/html", frame->IsErrorDocument(), /*view_source=*/false);
}

std::vector<SuperBoostRow> SuperBoostRowsForPage(Profile* profile, content::WebContents* contents) {
  SuperBoostService* service = profile ? SuperBoostService::Get(profile) : nullptr;
  if (!service || !contents) return {};
  content::RenderFrameHost* main = contents->GetPrimaryMainFrame();
  if (!SuperBoostMayAct(contents, main)) return {};
  const GURL& url = main->GetLastCommittedURL();
  const std::shared_ptr<const SuperBoostSnapshot> snapshot = service->engine()->snapshot();
  const ConfigService* config = ConfigService::Get();
  return SuperBoostRows(*snapshot, url.scheme(), url.host(), url.PathForRequest(), config && config->may_change_files(), service->engine()->script_gate());
}

}  // namespace crescent
