// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/content_blocking_mirror.h"

#include <memory>
#include <vector>

#include "base/callback_list.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/logging.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/rand_util.h"
#include "base/strings/stringprintf.h"
#include "base/task/single_thread_task_runner.h"
#include "base/time/time.h"
#include "base/scoped_observation.h"
#include "base/supports_user_data.h"
#include "base/values.h"
#include "components/prefs/pref_change_registrar.h"
#include "components/prefs/pref_service.h"
#include "components/user_prefs/user_prefs.h"
#include "content/public/browser/browser_context.h"
#include "crescent/content_blocking_prefs.h"
#include "extensions/browser/api/storage/storage_area_namespace.h"
#include "extensions/browser/api/storage/storage_frontend.h"
#include "extensions/browser/extension_registry.h"
#include "extensions/browser/extension_registry_observer.h"
#include "extensions/common/extension.h"

namespace crescent {
namespace {

const char kMirrorUserDataKey[] = "crescent.content_blocking_mirror";

class Mirror : public base::SupportsUserData::Data, public extensions::ExtensionRegistryObserver {
 public:
  Mirror(content::BrowserContext* context, PrefService* local_state)
      : session_(base::StringPrintf("%016llx", static_cast<unsigned long long>(base::RandUint64()))),
        context_(context),
        local_state_(local_state),
        registry_(extensions::ExtensionRegistry::Get(context)) {
    registry_observation_.Observe(registry_.get());
    local_.Init(local_state);
    local_.Add(kBlockAdsAndTrackersPref, base::BindRepeating(&Mirror::Write, base::Unretained(this)));
    local_.Add(kBlockCookieBannersPref, base::BindRepeating(&Mirror::Write, base::Unretained(this)));
    profile_.Init(user_prefs::UserPrefs::Get(context));
    profile_.Add(kBlockingSitesOffPref, base::BindRepeating(&Mirror::Write, base::Unretained(this)));
    Write();
  }

  ~Mirror() override { Detach(); }

  // Is the blocker loaded and enabled in the Profile? Never after Detach.
  bool Available() const { return !detached_ && registry_ && registry_->enabled_extensions().Contains(kBlockingExtensionId); }

  base::CallbackListSubscription AddAvailabilityCallback(base::RepeatingClosure callback) { return availability_.Add(std::move(callback)); }

  std::optional<ContentBlockingWrite> LastWrite() const {
    if (seq_ == 0) return std::nullopt;
    return ContentBlockingWrite{session_, seq_};
  }

  // The extension's acknowledgment, read from its storage.
  void ReadAck(base::OnceCallback<void(std::optional<ContentBlockingAck>)> done) {
    const extensions::Extension* extension = detached_ ? nullptr : registry_->enabled_extensions().GetByID(kBlockingExtensionId);
    if (!extension) {
      std::move(done).Run(std::nullopt);
      return;
    }
    extensions::StorageFrontend::Get(context_)->GetValues(scoped_refptr<const extensions::Extension>(extension), extensions::StorageAreaNamespace::kLocal,
                                                          std::vector<std::string>{kBlockingAckKey},
                                                          base::BindOnce(&Mirror::AckRead, weak_factory_.GetWeakPtr(), std::move(done)));
  }

  void Write() {
    if (detached_) return;
    const extensions::Extension* extension = registry_->enabled_extensions().GetByID(kBlockingExtensionId);
    if (!extension) return;  // written when it loads
    base::DictValue values;
    values.Set(kBlockingMirrorKey, MirrorValue(AdsAndTrackersBlocked(local_state_), CookieBannersBlocked(local_state_),
                                               BlockingSitesOff(user_prefs::UserPrefs::Get(context_)), session_, ++seq_));
    extensions::StorageFrontend::Get(context_)->Set(scoped_refptr<const extensions::Extension>(extension), extensions::StorageAreaNamespace::kLocal,
                                                    std::move(values), base::DoNothing());
  }

 private:
  // Lets go of everything that belongs to the Profile, once, in any order of calls. Called when the registry shuts down (the Profile's keyed services are shut down and
  // destroyed before its user data, so removing the observer from the registry later would touch a registry that is gone) and from the destructor.
  void Detach() {
    if (detached_) return;
    detached_ = true;
    registry_observation_.Reset();
    local_.Reset();
    profile_.Reset();
    registry_ = nullptr;
    context_ = nullptr;
    local_state_ = nullptr;
    VLOG(1) << "Crescent: the blocking mirror let go of its Profile.";
  }

  void OnShutdown(extensions::ExtensionRegistry*) override { Detach(); }

  void AckRead(base::OnceCallback<void(std::optional<ContentBlockingAck>)> done, extensions::StorageFrontend::GetResult result) {
    std::optional<ContentBlockingAck> ack;
    if (result.status.success && result.data) {
      if (const base::DictValue* value = result.data->FindDict(kBlockingAckKey)) {
        const std::string* session = value->FindString("session");
        const std::optional<int> seq = value->FindInt("seq");
        if (session && seq) ack = ContentBlockingAck{*session, *seq};
      }
    }
    std::move(done).Run(std::move(ack));
  }

  void OnExtensionLoaded(content::BrowserContext*, const extensions::Extension* extension) override {
    if (detached_ || extension->id() != kBlockingExtensionId) return;
    Write();
    availability_.Notify();
  }

  void OnExtensionUnloaded(content::BrowserContext*, const extensions::Extension* extension, extensions::UnloadedExtensionReason) override {
    if (!detached_ && extension->id() == kBlockingExtensionId) availability_.Notify();
  }

  bool detached_ = false;
  const std::string session_;  // this run of the browser, for this Profile: names the writes so a number from an earlier run is not mistaken for this one's
  int seq_ = 0;                // the number of the last write
  raw_ptr<content::BrowserContext> context_;
  raw_ptr<PrefService> local_state_;
  raw_ptr<extensions::ExtensionRegistry> registry_;
  PrefChangeRegistrar local_;
  PrefChangeRegistrar profile_;
  base::RepeatingClosureList availability_;
  base::ScopedObservation<extensions::ExtensionRegistry, extensions::ExtensionRegistryObserver> registry_observation_{this};
  base::WeakPtrFactory<Mirror> weak_factory_{this};
};

Mirror* MirrorOf(content::BrowserContext* context) {
  return context ? static_cast<Mirror*>(context->GetUserData(kMirrorUserDataKey)) : nullptr;
}

}  // namespace

void AttachContentBlockingMirror(content::BrowserContext* context, PrefService* local_state) {
  if (!context || !local_state || context->GetUserData(kMirrorUserDataKey)) return;
  if (!extensions::ExtensionRegistry::Get(context) || !user_prefs::UserPrefs::Get(context)) return;
  context->SetUserData(kMirrorUserDataKey, std::make_unique<Mirror>(context, local_state));
}

bool ContentBlockingAvailable(content::BrowserContext* context) {
  auto* mirror = MirrorOf(context);
  return mirror && mirror->Available();
}

base::CallbackListSubscription SubscribeToContentBlockingAvailability(content::BrowserContext* context, PrefService* local_state, base::RepeatingClosure on_change) {
  AttachContentBlockingMirror(context, local_state);
  auto* mirror = MirrorOf(context);
  return mirror ? mirror->AddAvailabilityCallback(std::move(on_change)) : base::CallbackListSubscription();
}

std::optional<ContentBlockingWrite> LastContentBlockingWrite(content::BrowserContext* context) {
  auto* mirror = MirrorOf(context);
  return mirror ? mirror->LastWrite() : std::nullopt;
}

void ReadContentBlockingAcknowledgment(content::BrowserContext* context, base::OnceCallback<void(std::optional<ContentBlockingAck>)> done) {
  if (auto* mirror = MirrorOf(context)) {
    mirror->ReadAck(std::move(done));
    return;
  }
  std::move(done).Run(std::nullopt);
}

void WriteContentBlockingMirror(content::BrowserContext* context) {
  if (auto* mirror = MirrorOf(context)) mirror->Write();
}

}  // namespace crescent
