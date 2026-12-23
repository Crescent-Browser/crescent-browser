// Copyright 2026 Crescent Authors. MIT License.
// Tells Chromium's external-extension route which copy of the blocking pack to install in a Profile (blocking_pack.h). It answers from disk alone, at every start:
// an extension its provider does not list is uninstalled, and a provider that waited for the network would hold back every other one.
#pragma once

#include "base/callback_list.h"
#include "base/values.h"
#include "chrome/browser/extensions/external_loader.h"

namespace crescent {

class BlockingPackLoader : public extensions::ExternalLoader {
 public:
  BlockingPackLoader();
  BlockingPackLoader(const BlockingPackLoader&) = delete;
  BlockingPackLoader& operator=(const BlockingPackLoader&) = delete;

 protected:
  void StartLoading() override;

 private:
  // Reads the state file off the UI thread and tells the provider: the first list, or a changed one.
  void Read(bool first);
  void Done(bool first, base::DictValue listing);

  friend class base::RefCountedThreadSafe<ExternalLoader>;
  ~BlockingPackLoader() override;

  base::CallbackListSubscription changes_;
};

}  // namespace crescent
