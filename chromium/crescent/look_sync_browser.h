// Copyright 2026 Crescent Authors. MIT License.
// How the person's Profiles and Spaces look travels with sync (SPEC 6.13): a computer that joins a library takes its Profiles' themes, their Spaces' looks and colours and where the tabs are from
// it, so Welcome does not ask for them again, and a look changed on one computer changes on the others. So does the order of the Space row (space_row_shared_policy.h). What is compared and who wins is native/core/sync/look_sync.h; this is the browser's part:
// reading the looks of the Profiles that sync, writing the ones that come in, and asking the vault. UI thread only.
#ifndef CRESCENT_LOOK_SYNC_BROWSER_H_
#define CRESCENT_LOOK_SYNC_BROWSER_H_

namespace crescent {

// From the first window on (a no-op after the first call).
void StartLookSync();
// The Hub computer's apply round, or a joined computer's, is over: the vault may hold new looks, and there may be new Spaces to give them to.
void LookSyncRoundApplied();

}  // namespace crescent

#endif  // CRESCENT_LOOK_SYNC_BROWSER_H_
