// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/content_blocking_mirror.h"

#include <algorithm>
#include <memory>
#include <string>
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
#include "base/timer/timer.h"
#include "base/scoped_observation.h"
#include "base/supports_user_data.h"
#include "base/values.h"
#include "components/prefs/pref_change_registrar.h"
#include "components/prefs/pref_service.h"
#include "components/user_prefs/user_prefs.h"
#include "content/public/browser/browser_context.h"
#include "crescent/blocking_handover.h"
#include "crescent/blocking_pack.h"
#include "crescent/content_blocking_prefs.h"
#include "extensions/browser/api/storage/storage_area_namespace.h"
#include "extensions/browser/api/storage/storage_frontend.h"
#include "extensions/browser/disable_reason.h"
#include "extensions/browser/extension_prefs.h"
#include "extensions/browser/extension_registrar.h"
#include "extensions/browser/extension_registry.h"
#include "extensions/browser/extension_registry_observer.h"
#include "extensions/browser/unloaded_extension_reason.h"
#include "extensions/common/extension.h"

namespace crescent {
namespace {

const char kMirrorUserDataKey[] = "crescent.content_blocking_mirror";
constexpr base::TimeDelta kFloorPatience = base::Seconds(30);
constexpr base::TimeDelta kPackPoll = base::Milliseconds(500);  // how often the pack's acknowledgment is looked for while one is awaited

class Mirror : public base::SupportsUserData::Data, public extensions::ExtensionRegistryObserver {
 public:
  Mirror(content::BrowserContext* context, PrefService* local_state)
      : session_(base::StringPrintf("%016llx", static_cast<unsigned long long>(base::RandUint64()))),
        context_(context),
        local_state_(local_state),
        registry_(extensions::ExtensionRegistry::Get(context)),
        handover_(PackBlockedLastTime(context, local_state)) {
    registry_observation_.Observe(registry_.get());
    local_.Init(local_state);
    local_.Add(kBlockAdsAndTrackersPref, base::BindRepeating(&Mirror::Changed, base::Unretained(this)));
    local_.Add(kBlockCookieBannersPref, base::BindRepeating(&Mirror::Changed, base::Unretained(this)));
    profile_.Init(user_prefs::UserPrefs::Get(context));
    profile_.Add(kBlockingSitesOffPref, base::BindRepeating(&Mirror::Changed, base::Unretained(this)));
    if (BlockingPackId().empty()) {  // no pack is pinned: the floor alone, as if the pack did not exist
      Write();
      return;
    }
    Do(handover_.Started());
    if (ThePack()) {
      Do(handover_.PackLoaded());
    } else {
      Write();
    }
  }

  ~Mirror() override { Detach(); }

  // Is the blocker loaded and enabled in the Profile? Never after Detach.
  bool Available() const { return !detached_ && registry_ && registry_->enabled_extensions().Contains(kBlockingExtensionId); }

  base::CallbackListSubscription AddAvailabilityCallback(base::RepeatingClosure callback) { return availability_.Add(std::move(callback)); }

  std::string PackInCharge() const {
    const extensions::Extension* pack = ThePack();
    return pack && handover_.pack_blocks() ? pack->VersionString() : std::string();
  }

  std::optional<ContentBlockingWrite> LastWrite() const {
    if (seq_ == 0) return std::nullopt;
    return ContentBlockingWrite{session_, seq_};
  }

  // What has been applied by every blocker that has to: the floor, and the pack where it is loaded. Nothing until all of them have answered in this run.
  void ReadAck(base::OnceCallback<void(std::optional<ContentBlockingAck>)> done) {
    if (!handover_.pack_loaded()) {
      if (handover_.pack_blocks()) {
        std::move(done).Run(std::nullopt);  // away for a moment: the floor may have answered, but it is not blocking ads
        return;
      }
      ReadAckOf(Enabled(kBlockingExtensionId), std::move(done));
      return;
    }
    ReadAckOf(ThePack(), base::BindOnce(&Mirror::PackAckRead, weak_factory_.GetWeakPtr(), std::move(done)));
  }

  // The state, to both blockers under one number. The floor is told to leave ads and trackers alone while the pack has them.
  void Write() {
    if (detached_) return;
    const bool ads = AdsAndTrackersBlocked(local_state_);
    const extensions::Extension* floor = Enabled(kBlockingExtensionId);
    const extensions::Extension* pack = ThePack();
    if (!floor && !pack) return;  // written when one loads
    ++seq_;
    if (BlockingPackId().empty()) {
      WriteTo(floor, ads);
      return;
    }
    pack_told_to_block_ = ads;
    if (pack) WriteTo(pack, ads);
    if (!floor) return;
    WriteTo(floor, ads && !handover_.pack_blocks());
    floor_check_.Start(FROM_HERE, floor_patience_, base::BindOnce(&Mirror::CheckTheFloor, base::Unretained(this)));
  }

  // A switch or the list of sites changed.
  void Changed() {
    BlockingHandover::Actions actions = handover_.Changed(AdsAndTrackersBlocked(local_state_));
    actions.write = true;
    Do(actions);
  }

 private:
  // The switch is the whole browser's and may have gone off while this Profile was closed: that took the pack out of charge here too (blocking_handover.h). And a pack that is not
  // installed blocks nothing, whatever was so last time: an older Crescent may have taken it away in between, for example.
  static bool PackBlockedLastTime(content::BrowserContext* context, PrefService* local_state) {
    if (BlockingPackId().empty()) return false;
    PrefService* prefs = user_prefs::UserPrefs::Get(context);
    if (!prefs->GetBoolean(kBlockingPackBlocksPref)) return false;
    const bool installed = extensions::ExtensionPrefs::Get(context)->GetInstalledExtensionInfo(BlockingPackId()).has_value();
    if (!installed || !AdsAndTrackersBlocked(local_state)) prefs->SetBoolean(kBlockingPackBlocksPref, false);
    return prefs->GetBoolean(kBlockingPackBlocksPref);
  }

  const extensions::Extension* Enabled(const std::string& id) const {
    return detached_ || id.empty() ? nullptr : registry_->enabled_extensions().GetByID(id);
  }

  const extensions::Extension* ThePack() const {
    const extensions::Extension* pack = Enabled(BlockingPackId());
    return IsManagedBlockingPack(pack) ? pack : nullptr;
  }

  // The floor has to follow too: rules it did not remove would block next to the pack's, and rules it did not add would leave nobody blocking. It answers when it has. If it
  // has not after a while, it is told again, less and less often.
  void CheckTheFloor() {
    ReadAckOf(Enabled(kBlockingExtensionId), base::BindOnce(
                                        [](base::WeakPtr<Mirror> self, int seq, std::optional<ContentBlockingAck> ack) {
                                          if (!self || seq != self->seq_) return;  // a newer write has a check of its own
                                          if (ack && ack->session == self->session_ && ack->seq >= seq) {
                                            self->floor_patience_ = kFloorPatience;
                                            return;
                                          }
                                          self->floor_patience_ = std::min(self->floor_patience_ * 2, base::Hours(1));
                                          self->Write();
                                        },
                                        weak_factory_.GetWeakPtr(), seq_));
  }

  void WriteTo(const extensions::Extension* extension, bool ads_and_trackers) {
    base::DictValue values;
    values.Set(kBlockingMirrorKey,
               MirrorValue(ads_and_trackers, CookieBannersBlocked(local_state_), BlockingSitesOff(user_prefs::UserPrefs::Get(context_)), session_, seq_));
    extensions::StorageFrontend::Get(context_)->Set(scoped_refptr<const extensions::Extension>(extension), extensions::StorageAreaNamespace::kLocal,
                                                    std::move(values), base::DoNothing());
  }

  void ReadAckOf(const extensions::Extension* extension, base::OnceCallback<void(std::optional<ContentBlockingAck>)> done) {
    if (!extension) {
      std::move(done).Run(std::nullopt);
      return;
    }
    extensions::StorageFrontend::Get(context_)->GetValues(scoped_refptr<const extensions::Extension>(extension), extensions::StorageAreaNamespace::kLocal,
                                                          std::vector<std::string>{kBlockingAckKey},
                                                          base::BindOnce(&Mirror::AckRead, weak_factory_.GetWeakPtr(), std::move(done)));
  }

  // The pack's half of ReadAck: the floor is asked next, and the older of the two answers is the answer.
  void PackAckRead(base::OnceCallback<void(std::optional<ContentBlockingAck>)> done, std::optional<ContentBlockingAck> pack) {
    if (!pack || pack->session != session_) {
      std::move(done).Run(std::nullopt);
      return;
    }
    ReadAckOf(Enabled(kBlockingExtensionId), base::BindOnce(
                                        [](base::OnceCallback<void(std::optional<ContentBlockingAck>)> done, int pack_seq, std::optional<ContentBlockingAck> floor) {
                                          if (floor) floor->seq = std::min(floor->seq, pack_seq);
                                          std::move(done).Run(std::move(floor));
                                        },
                                        std::move(done), pack->seq));
  }

  // Does what the handover decided. The order matters: a silent pack is switched off before the floor is told to block.
  void Do(BlockingHandover::Actions actions) {
    if (detached_) return;
    if (actions.stop_waiting) StopWaiting();
    if (actions.save) user_prefs::UserPrefs::Get(context_)->SetBoolean(kBlockingPackBlocksPref, handover_.pack_blocks());
    if (actions.disable_pack) {
      LOG(WARNING) << "Crescent: the blocking pack did not answer; the blocker in the app takes over.";
      StopWaiting();
      extensions::ExtensionRegistrar::Get(context_)->DisableExtension(BlockingPackId(), {extensions::disable_reason::DISABLE_USER_ACTION});
    }
    if (actions.write) Write();
    if (actions.wait_seconds) {
      pack_wait_.Start(FROM_HERE, base::Seconds(actions.wait_seconds), base::BindOnce(&Mirror::PackWaitEnded, base::Unretained(this)));
      pack_poll_.Start(FROM_HERE, kPackPoll, base::BindRepeating(&Mirror::LookForPackAck, base::Unretained(this)));
    }
  }

  void StopWaiting() {
    pack_wait_.Stop();
    pack_poll_.Stop();
  }

  void PackWaitEnded() {
    StopWaiting();
    Do(handover_.WaitEnded());
  }

  void LookForPackAck() {
    ReadAckOf(ThePack(), base::BindOnce(
                                    [](base::WeakPtr<Mirror> self, std::optional<ContentBlockingAck> ack) {
                                      if (!self || !ack || !self->pack_wait_.IsRunning()) return;
                                      if (ack->session == self->session_ && ack->seq >= self->seq_) self->Do(self->handover_.PackAcknowledged(self->pack_told_to_block_));
                                    },
                                    weak_factory_.GetWeakPtr()));
  }

  // Lets go of everything that belongs to the Profile, once, in any order of calls. Called when the registry shuts down (the Profile's keyed services are shut down and
  // destroyed before its user data, so removing the observer from the registry later would touch a registry that is gone) and from the destructor.
  void Detach() {
    if (detached_) return;
    detached_ = true;
    StopWaiting();
    floor_check_.Stop();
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
    if (detached_) return;
    if (IsManagedBlockingPack(extension)) {
      Do(handover_.PackLoaded());
      return;
    }
    if (extension->id() != kBlockingExtensionId) return;
    Write();
    availability_.Notify();
  }

  void OnExtensionUnloaded(content::BrowserContext*, const extensions::Extension* extension, extensions::UnloadedExtensionReason reason) override {
    if (IsManagedBlockingPack(extension)) {
      if (!detached_ && reason != extensions::UnloadedExtensionReason::PROFILE_SHUTDOWN) {
        Do(handover_.PackUnloaded(reason == extensions::UnloadedExtensionReason::UPDATE));
      }
      return;
    }
    if (!detached_ && extension->id() == kBlockingExtensionId) availability_.Notify();
  }

  bool detached_ = false;
  const std::string session_;  // this run of the browser, for this Profile: names the writes so a number from an earlier run is not mistaken for this one's
  int seq_ = 0;                // the number of the last write
  raw_ptr<content::BrowserContext> context_;
  raw_ptr<PrefService> local_state_;
  raw_ptr<extensions::ExtensionRegistry> registry_;
  BlockingHandover handover_;
  bool pack_told_to_block_ = false;  // in the latest write
  base::OneShotTimer pack_wait_;
  base::RepeatingTimer pack_poll_;
  base::OneShotTimer floor_check_;
  base::TimeDelta floor_patience_ = kFloorPatience;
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

std::string BlockingPackInCharge(content::BrowserContext* context) {
  auto* mirror = MirrorOf(context);
  return mirror ? mirror->PackInCharge() : std::string();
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
