// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/download_manager_signal.h"

#include <utility>

#include "base/no_destructor.h"

namespace crescent {
namespace {

base::RepeatingCallbackList<void(content::BrowserContext*)>& Watchers() {
  static base::NoDestructor<base::RepeatingCallbackList<void(content::BrowserContext*)>> watchers;
  return *watchers;
}

}  // namespace

void DownloadManagerMade(content::BrowserContext* context) {
  Watchers().Notify(context);
}

base::CallbackListSubscription WatchDownloadManagers(
    base::RepeatingCallback<void(content::BrowserContext*)> made) {
  return Watchers().Add(std::move(made));
}

}  // namespace crescent
