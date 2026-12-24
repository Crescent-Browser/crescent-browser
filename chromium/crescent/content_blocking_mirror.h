// Copyright 2026 Crescent Authors. MIT License.
// Keeps the built-in blocking extension told what the browser's preferences say (docs/implementation-status.md, "Blocking ads, trackers and cookie banners on the
// computer"): the two switches (local state) and the Profile's list of sites with blocking off. The truth stays in the preferences; this writes
// {v, adsAndTrackers, cookieBanners, sitesOff} into the extension's chrome.storage.local, which raises storage.onChanged in the extension, whose service worker then
// changes its rules. One object per Profile, owned by the Profile; nothing is sent anywhere.
//
// Where the blocking pack (blocking_pack.h) is installed it is told the same, and which of the two blocks ads and trackers is decided here (blocking_handover.h).
//
// It also knows whether the blocker is there: loaded and enabled in the Profile. The shield and Settings say "blocking" only where it is, so a build or a Profile
// without the extension never promises protection it does not give.
//
// Teardown: when a Profile is destroyed its keyed services (the extension registry among them) are shut down and destroyed before its user data, which owns this
// object. It therefore lets go of the registry and the preferences when the registry says it is shutting down (OnShutdown), and its destructor does nothing more
// than the same, once.
#pragma once

#include <optional>
#include <string>

#include "base/callback_list.h"
#include "base/functional/callback.h"

class PrefService;

namespace content {
class BrowserContext;
}

namespace crescent {

// Starts mirroring for a Profile (once: a second call does nothing). `local_state` outlives every Profile.
void AttachContentBlockingMirror(content::BrowserContext* context, PrefService* local_state);

// Is the built-in blocker loaded and enabled in this Profile (the original Profile of a private window)? False before it loads, where this build does not ship it,
// and after the Profile began shutting down.
bool ContentBlockingAvailable(content::BrowserContext* context);

// Calls `on_change` when the blocker is loaded or unloaded in the Profile. Starts mirroring for the Profile if that has not begun, so that a window that opens before
// the blocker has loaded hears of it. The subscription may outlive the Profile.
base::CallbackListSubscription SubscribeToContentBlockingAvailability(content::BrowserContext* context, PrefService* local_state, base::RepeatingClosure on_change);

// The version of the blocking pack that blocks ads and trackers in the Profile now; empty while the blocker in the app does. For the one line in Settings by which a person who
// writes in can say which lists they have.
std::string BlockingPackInCharge(content::BrowserContext* context);

// One write of the mirror: the run of the browser that made it and its number (written into the extension's storage with the state; the extension writes the pair back
// when a pass that applied it is done).
struct ContentBlockingWrite {
  std::string session;
  int seq = 0;
};

// The last write the mirror made for the Profile; none if it has made none (no blocker loaded). Asked right after a preference changed, it is that change's write.
std::optional<ContentBlockingWrite> LastContentBlockingWrite(content::BrowserContext* context);

// What the extension last acknowledged: the run and number of the write its last finished pass applied.
struct ContentBlockingAck {
  std::string session;
  int seq = 0;
};

// Reads the extension's acknowledgment from its storage. `done` gets none if there is no blocker, it has written none, or the Profile is shutting down (it may not be called at all
// if the mirror is gone first). The page reload that waits for it, and the rules for waiting, are in content_blocking_site.cc and content_blocking_policy.h.
void ReadContentBlockingAcknowledgment(content::BrowserContext* context, base::OnceCallback<void(std::optional<ContentBlockingAck>)> done);

// Writes the mirror now (a Profile's list was emptied by a clear of browsing data, for example). Does nothing before AttachContentBlockingMirror.
void WriteContentBlockingMirror(content::BrowserContext* context);

}  // namespace crescent
