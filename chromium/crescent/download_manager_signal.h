// Copyright 2026 Crescent Authors. MIT License.
// Says when Chromium makes a Profile's download manager, so that nothing of
// Crescent's makes one: a private window's is made when something first needs
// it (a download, the Downloads page, the list), not as the window opens.
// Chromium's download service calls DownloadManagerMade (patch 0008).
#pragma once

#include "base/callback_list.h"
#include "base/functional/callback.h"

namespace content {
class BrowserContext;
}

namespace crescent {

// `context`'s download manager has been made.
void DownloadManagerMade(content::BrowserContext* context);

// Runs `made` for every manager made from now on, while the subscription lives.
// It runs while the manager is being set up: post what uses it.
base::CallbackListSubscription WatchDownloadManagers(
    base::RepeatingCallback<void(content::BrowserContext*)> made);

}  // namespace crescent
