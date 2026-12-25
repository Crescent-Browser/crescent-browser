// Copyright 2026 Crescent Authors. MIT License.
// Tells Chromium's external-extension route which blocking pack a Profile is to have (blocking_pack.h), and takes away one it is not to have. It answers from disk alone, at
// every start: an extension its provider does not list is uninstalled, and a provider that waited for the network would hold back every other one.
//
// The state file names one pack, or none, and every Profile moves to it, whenever it is opened: a Profile that was closed while a bad pack was taken back is put right at its next
// start. Chromium installs a newer version over an older one by itself but never an older one over a newer. For that the pack is uninstalled here first, and listed when
// its data is gone.
#pragma once

#include <optional>

#include "base/callback_list.h"
#include "base/memory/raw_ptr.h"
#include "base/scoped_observation.h"
#include "base/timer/timer.h"
#include "base/values.h"
#include "chrome/browser/extensions/external_loader.h"
#include "crescent/blocking_pack.h"
#include "extensions/browser/extension_registry.h"
#include "extensions/browser/extension_registry_observer.h"

namespace crescent {

class BlockingPackLoader : public extensions::ExternalLoader, public extensions::ExtensionRegistryObserver {
 public:
  explicit BlockingPackLoader(content::BrowserContext* context);
  BlockingPackLoader(const BlockingPackLoader&) = delete;
  BlockingPackLoader& operator=(const BlockingPackLoader&) = delete;

 protected:
  void StartLoading() override;

 private:
  friend class base::RefCountedThreadSafe<ExternalLoader>;
  ~BlockingPackLoader() override;

  void Read();
  void OnRead(BlockingPackState state);
  void Reconcile();
  void ReconcileSoon();
  void Publish(base::DictValue listing);
  void TryAgainIfSilent();
  const extensions::Extension* Installed() const;  // under the pack's id, whoever put it there
  const extensions::Extension* Managed() const;    // the pack

  void OnExtensionInstalled(content::BrowserContext* context, const extensions::Extension* extension, bool is_update) override;
  void OnShutdown(extensions::ExtensionRegistry* registry) override;

  raw_ptr<content::BrowserContext> context_;
  base::CallbackListSubscription changes_;
  base::ScopedObservation<extensions::ExtensionRegistry, extensions::ExtensionRegistryObserver> registry_{this};
  bool owed_ = false;     // the provider asked for the list and has not had it: the first answer is another call than a change
  bool reading_ = false;  // one read at a time, and one more when something changed meanwhile, so that an old answer never comes last
  bool changed_ = false;
  bool removing_ = false;
  bool known_ = false;
  base::TimeTicks tried_;
  std::optional<BlockingPackFile> wanted_;
  base::OneShotTimer again_;
  base::DictValue published_;
};

}  // namespace crescent
