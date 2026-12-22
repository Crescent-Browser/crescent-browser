// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/pages_profile.h"

#include <memory>
#include <string>
#include <utility>

#include "base/callback_list.h"
#include "base/functional/bind.h"
#include "chrome/browser/profiles/profile.h"
#include "crescent/config_service.h"
#include "crescent/pages_service.h"
#include "crescent/script_runner.h"

namespace crescent {

namespace {

const char kPagesServiceKey[] = "crescent.pages_service";

class BrowserPagesHost : public PagesHost {
 public:
  BrowserPagesHost() = default;
  ~BrowserPagesHost() override = default;

  base::FilePath ConfigFolder() override {
    ConfigService* config = ConfigService::Get();
    return config ? config->config_folder() : base::FilePath();
  }
  std::string ProgramsRefusal() override { return ScriptRunner::Get().StartRefusal(); }
  uint64_t RunScript(ScriptRequest request, base::OnceCallback<void(ScriptResult)> done) override {
    return ScriptRunner::Get().Run(std::move(request), std::move(done));
  }
  void CancelScript(uint64_t run) override { ScriptRunner::Get().Cancel(run); }

  void Follow(base::CallbackListSubscription changes) { changes_ = std::move(changes); }

 private:
  base::CallbackListSubscription changes_;
};

}  // namespace

PagesService* PagesServiceIfExists(Profile* profile) {
  return profile ? static_cast<PagesService*>(profile->GetUserData(kPagesServiceKey)) : nullptr;
}

PagesService* PagesServiceFor(Profile* profile) {
  if (!profile || !profile->IsRegularProfile()) return nullptr;
  if (PagesService* service = PagesServiceIfExists(profile)) return service;
  auto host = std::make_unique<BrowserPagesHost>();
  BrowserPagesHost* browser_host = host.get();
  auto owned = std::make_unique<PagesService>(std::move(host));
  PagesService* service = owned.get();
  // The host is the service's own, so the subscription goes with the service.
  if (ConfigService* config = ConfigService::Get()) browser_host->Follow(config->SubscribeToPages(base::BindRepeating(&PagesService::Reload, service->AsWeakPtr())));
  profile->SetUserData(kPagesServiceKey, std::move(owned));
  service->Reload();
  return service;
}

}  // namespace crescent
