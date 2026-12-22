// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/superboost_service.h"

#include <optional>
#include <set>
#include <utility>

#include "base/functional/bind.h"
#include "base/one_shot_event.h"
#include "base/task/task_traits.h"
#include "base/task/thread_pool.h"
#include "chrome/browser/profiles/profile.h"
#include "components/keyed_service/content/browser_context_keyed_service_factory.h"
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
#include "extensions/common/extension.h"
#include "url/gurl.h"

namespace crescent {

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
  extensions::ExtensionSystem::Get(profile_)->ready().Post(FROM_HERE, base::BindOnce(&SuperBoostService::OnExtensionsReady, weak_factory_.GetWeakPtr()));
}

SuperBoostService::~SuperBoostService() = default;

// static
SuperBoostService* SuperBoostService::Get(Profile* profile) { return SuperBoostServiceFactory::GetForProfile(profile); }

void SuperBoostService::Shutdown() {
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
}

SuperBoostServiceFactory::~SuperBoostServiceFactory() = default;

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

std::vector<SuperBoostRow> SuperBoostRowsForPage(Profile* profile, content::WebContents* contents) {
  SuperBoostService* service = profile ? SuperBoostService::Get(profile) : nullptr;
  if (!service || !contents) return {};
  content::RenderFrameHost* main = contents->GetPrimaryMainFrame();
  if (!SuperBoostMayAct(contents, main)) return {};
  const GURL& url = main->GetLastCommittedURL();
  const std::shared_ptr<const SuperBoostSnapshot> snapshot = service->engine()->snapshot();
  const ConfigService* config = ConfigService::Get();
  return SuperBoostRows(*snapshot, url.scheme(), url.host(), url.PathForRequest(), config && config->may_change_files());
}

}  // namespace crescent
