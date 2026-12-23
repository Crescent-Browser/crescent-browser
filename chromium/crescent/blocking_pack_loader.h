// Copyright 2026 Crescent Authors. MIT License.
// Tells Chromium's external-extension route which copy of the blocking pack to install in a Profile (blocking_pack.h). It answers from disk alone, at every start:
// an extension its provider does not list is uninstalled, and a provider that waited for the network would hold back every other one.
#pragma once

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
  friend class base::RefCountedThreadSafe<ExternalLoader>;
  ~BlockingPackLoader() override;
};

}  // namespace crescent
