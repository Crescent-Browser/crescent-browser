// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/pages_profile.h"

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "base/callback_list.h"
#include "base/functional/bind.h"
#include "base/memory/raw_ptr.h"
#include "base/values.h"
#include "build/build_config.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/profiles/profile.h"
#include "components/prefs/pref_change_registrar.h"
#include "components/prefs/pref_service.h"
#include "components/prefs/scoped_user_pref_update.h"
#include "content/public/browser/storage_partition.h"
#include "crescent/config_service.h"
#include "crescent/history_source_browser.h"
#include "crescent/pages_consent_prefs.h"
#include "crescent/pages_service.h"
#include "crescent/script_runner.h"
#include "crescent/secret_source.h"
#if !BUILDFLAG(IS_WIN)
#include "crescent/secrets_service.h"
#endif
#include "services/network/public/cpp/shared_url_loader_factory.h"

namespace crescent {

namespace {

const char kPagesServiceKey[] = "crescent.pages_service";

class BrowserPagesHost : public PagesHost {
 public:
  explicit BrowserPagesHost(Profile* profile) : profile_(profile) {}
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
  // The answer is Local State's: it is this computer's, never a file of the config folder and never synced.
  std::set<std::string> AllowedHosts(const std::string& page) override {
    std::set<std::string> hosts;
    PrefService* local = g_browser_process ? g_browser_process->local_state() : nullptr;
    if (!local) return hosts;
    if (const base::ListValue* kept = local->GetDict(kPagesAllowedHostsPref).FindList(page)) {
      for (const base::Value& host : *kept) {
        if (host.is_string()) hosts.insert(host.GetString());
      }
    }
    return hosts;
  }
  std::vector<std::string> AllowedPages() override {
    std::vector<std::string> pages;
    if (PrefService* local = g_browser_process ? g_browser_process->local_state() : nullptr) {
      for (const auto [page, hosts] : local->GetDict(kPagesAllowedHostsPref)) pages.push_back(page);
    }
    return pages;
  }
  void SetAllowedHosts(const std::string& page, const std::set<std::string>& hosts) override {
    PrefService* local = g_browser_process ? g_browser_process->local_state() : nullptr;
    if (!local) return;
    ScopedDictPrefUpdate update(local, kPagesAllowedHostsPref);
    if (hosts.empty()) {
      update->Remove(page);
      return;
    }
    base::ListValue kept;
    for (const std::string& host : hosts) kept.Append(host);
    update->Set(page, std::move(kept));
  }
  void WatchAllowed(base::RepeatingClosure changed) override {
    // Local State is the browser's, one for every Profile: a change made through any of them is heard here.
    if (!g_browser_process || !g_browser_process->local_state()) return;
    allowed_.Init(g_browser_process->local_state());
    allowed_.Add(kPagesAllowedHostsPref, std::move(changed));
  }
  // The history agreements are the Profile's: each Profile has its own history.
  std::vector<std::string> AllowedHistory(const std::string& page) override {
    std::vector<std::string> hosts;
    if (const base::ListValue* kept = profile_->GetPrefs()->GetDict(kPagesHistoryHostsPref).FindList(page)) {
      for (const base::Value& host : *kept) {
        if (host.is_string()) hosts.push_back(host.GetString());
      }
    }
    return hosts;
  }
  void SetAllowedHistory(const std::string& page, const std::vector<std::string>& hosts) override {
    ScopedDictPrefUpdate update(profile_->GetPrefs(), kPagesHistoryHostsPref);
    if (hosts.empty()) {
      update->Remove(page);
      return;
    }
    base::ListValue kept;
    for (const std::string& host : hosts) kept.Append(host);
    update->Set(page, std::move(kept));
  }
  std::vector<std::string> AllowedHistoryPages() override {
    std::vector<std::string> pages;
    for (const auto [page, hosts] : profile_->GetPrefs()->GetDict(kPagesHistoryHostsPref)) pages.push_back(page);
    return pages;
  }
  HistorySource* History() override {
    if (!history_) history_ = MakeHistorySource(profile_);
    return history_.get();
  }
  scoped_refptr<network::SharedURLLoaderFactory> LoaderFactory() override {
    return profile_->GetDefaultStoragePartition()->GetURLLoaderFactoryForBrowserProcess();
  }

#if BUILDFLAG(IS_WIN)
  SecretSource Secrets() override { return SecretSource(); }
  void WatchSecrets(base::RepeatingCallback<void(const std::string&)>) override {}
#else
  SecretSource Secrets() override {
    return base::BindRepeating(
        [](const std::vector<std::string>& names, base::OnceCallback<void(SecretAnswer)> done) { SecretsService::Get().Values(names, std::move(done)); });
  }
  void WatchSecrets(base::RepeatingCallback<void(const std::string&)> changed) override { secrets_ = SecretsService::Get().OnChanged(std::move(changed)); }
#endif

  void Follow(base::CallbackListSubscription changes) { changes_ = std::move(changes); }

 private:
  const raw_ptr<Profile> profile_;  // the service that owns this is the Profile's own data
  base::CallbackListSubscription changes_;
  base::CallbackListSubscription secrets_;
  PrefChangeRegistrar allowed_;
  std::unique_ptr<HistorySource> history_;
};

}  // namespace

PagesService* PagesServiceIfExists(Profile* profile) {
  return profile ? static_cast<PagesService*>(profile->GetUserData(kPagesServiceKey)) : nullptr;
}

PagesService* PagesServiceFor(Profile* profile) {
  if (!profile || !profile->IsRegularProfile()) return nullptr;
  if (PagesService* service = PagesServiceIfExists(profile)) return service;
  auto host = std::make_unique<BrowserPagesHost>(profile);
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
