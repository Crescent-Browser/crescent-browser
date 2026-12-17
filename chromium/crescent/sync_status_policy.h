// Copyright 2026 Crescent Authors. MIT License.
// The sync status button beside the sidebar toggle (prism_views.cc): a cloud and one short word saying how the Profile in the window syncs. Pure: the facts are read from MacSync, DesktopSyncJoin
// and CloudAccount by the view; this decides the word, the sentence for the tooltip and the accessible name, and whether the button shows at all. Tested in sidebar_policy_smoke (SYNC_STATUS_PASS).
#pragma once

#include <string>
#include <utility>

namespace crescent {

// MacSync's phase (mac_sync.h: View::Phase), copied so this header needs no browser types.
enum class SyncStatusPhase { kOff, kWaiting, kUpdateHub, kChoose, kLinking, kSyncing, kUpToDate, kHubSilent, kNeedsWindow, kError };

// A move of the library to or from Crescent Cloud that waits for the person (hosted_move_text.h: NeedFor).
enum class MoveNeed { kNone, kKit, kDisk, kSignIn };

// A Crescent Cloud plan that ends and waits for the person while the browser can still be used (plan_end_text.h: NeedFor).
enum class PlanNeed { kNone, kChoose, kSpace, kSignIn };

struct SyncStatusFacts {
  bool cloud = false;          // this Mac syncs through Crescent Cloud, not a Hub: the sentences say so
  bool hub_mac = false;        // this Mac hosts the account's Hub, which publishes the Profile to the other computers and the phones
  bool paused = false;         // the connection to the Hub is paused (DesktopSyncJoin's phase "paused")
  bool profile_linked = false; // the Profile in the window syncs through this Mac's connection to the Hub
  bool removed = false;        // the Hub Mac removed this Mac (MacSync's error DEVICE_REVOKED)
  bool hub_silent = false;     // this Mac's own pulls say the Hub does not answer now (DesktopSyncJoin::View::Reach::kSilent)
  SyncStatusPhase phase = SyncStatusPhase::kOff;
  int unsent = 0;              // commands waiting to be sent
  bool unplaced = false;       // things from the Hub that this Profile could not put anywhere (MacSync: View::unplaced)
  MoveNeed move = MoveNeed::kNone;
  PlanNeed plan = PlanNeed::kNone;
  std::u16string moved_waiting;  // the sentence while the library is on a computer this Mac cannot reach yet (hosted_follow_policy.h: WaitingText), "" otherwise
};

enum class SyncStatusKind { kHidden, kNotSyncing, kSynced, kSyncing, kOffline, kPaused, kError, kSetUp, kWaiting, kPartial };

struct SyncStatus {
  SyncStatusKind kind = SyncStatusKind::kHidden;
  std::u16string word;      // one short word beside the cloud ("" when hidden)
  std::u16string sentence;  // the tooltip and the accessible name
};

// A Mac that never set sync up shows nothing (a "Not syncing" on every window of someone who does not use sync would be noise); once sync is set up on this Mac, a Profile that is not part of it says "Not syncing".
// The Hub's not answering is "Offline" (Settings > Account says "Your Hub isn't answering").
inline SyncStatus SyncStatusOf(const SyncStatusFacts& facts) {
  auto make = [&facts](SyncStatusKind kind, const char16_t* word, const char16_t* sentence) {
    SyncStatus status{kind, word, sentence};
    if (facts.cloud) {
      // The longer name first, so that "your Hub Mac" is not read as "your Hub".
      for (const auto& [from, to] : {std::pair<std::u16string, std::u16string>{u"your Hub Mac", u"your first Mac"},
                                     {u"Your Hub", u"Crescent Cloud"},
                                     {u"your Hub", u"Crescent Cloud"}}) {
        for (size_t at = status.sentence.find(from); at != std::u16string::npos; at = status.sentence.find(from, at + to.size()))
          status.sentence.replace(at, from.size(), to);
      }
    }
    return status;
  };
  // First: a move that waits for the person shows whatever else this Mac is in the middle of, signed out included. Its sentences name no Hub, so both kinds of Mac read them alike.
  switch (facts.move) {
    case MoveNeed::kNone: break;
    case MoveNeed::kKit:
      return {SyncStatusKind::kError, u"Save Kit", u"Moving your library waits for you to save your new Recovery Kit. Open Settings > Account."};
    case MoveNeed::kDisk:
      return {SyncStatusKind::kError, u"Disk full", u"Moving your library needs more free space on this Mac. Open Settings > Account."};
    case MoveNeed::kSignIn:
      return {SyncStatusKind::kError, u"Sign in", u"Moving your library waits for you to sign back in. Open Settings > Account."};
  }
  // Then a plan that ends, for the same reason: what it asks for has a date.
  switch (facts.plan) {
    case PlanNeed::kNone: break;
    case PlanNeed::kChoose:
      return {SyncStatusKind::kError, u"Plan ends", u"Your Crescent Cloud plan is ending. Choose a computer for your library. Open Settings > Account."};
    case PlanNeed::kSpace:
      return {SyncStatusKind::kError, u"No room", u"The computer chosen for your library doesn’t have enough space for it. Open Settings > Account."};
    case PlanNeed::kSignIn:
      return {SyncStatusKind::kError, u"Sign in", u"Your Crescent Cloud plan is ending. Sign out and sign in again. Open Settings > Account."};
  }
  if (facts.hub_mac) return make(SyncStatusKind::kSynced, u"Synced", u"Synced. This Mac is your Hub: your other computers and phones sync with it.");
  if (facts.paused) return make(SyncStatusKind::kPaused, u"Paused", u"Sync with your Hub is paused. Open Settings > Account to resume.");
  if (facts.phase == SyncStatusPhase::kOff) return SyncStatus{};  // sync is not set up on this Mac
  if (facts.removed) return make(SyncStatusKind::kNotSyncing, u"Not syncing", u"Your Hub removed this Mac. Nothing was deleted here; open Settings > Account to sign in again.");
  // The choice that sets this Mac up comes first: until it is made no Profile is linked yet, and "Not syncing" would tell the person the choice they are being asked for is not needed.
  if (facts.phase == SyncStatusPhase::kChoose) return make(SyncStatusKind::kSetUp, u"Set up", u"This Mac needs one choice before it syncs. Open Settings > Account.");
  if (!facts.profile_linked) return make(SyncStatusKind::kNotSyncing, u"Not syncing", u"This Profile stays on this Mac; it is not part of your Hub.");
  // The library moved to a computer this Mac cannot reach: that is what is said, whatever the old place does or answers. A click opens Settings > Account, where Try Again is.
  if (!facts.moved_waiting.empty()) return SyncStatus{SyncStatusKind::kOffline, u"Offline", facts.moved_waiting};
  switch (facts.phase) {
    case SyncStatusPhase::kWaiting: return make(SyncStatusKind::kSyncing, u"Syncing", u"Syncing. Waiting for your Hub's first answer.");
    case SyncStatusPhase::kLinking:
    case SyncStatusPhase::kSyncing: return make(SyncStatusKind::kSyncing, u"Syncing", u"Syncing with your Hub.");
    case SyncStatusPhase::kHubSilent: return make(SyncStatusKind::kOffline, u"Offline", u"Offline. Your Hub isn't answering. Changes on this Mac sync when it does.");
    case SyncStatusPhase::kUpToDate:
      if (facts.hub_silent) return make(SyncStatusKind::kOffline, u"Offline", u"Offline. Your Hub isn't answering. Changes on this Mac sync when it does.");
      if (facts.unsent > 0) return make(SyncStatusKind::kSyncing, u"Syncing", u"Syncing. Changes on this Mac are waiting to be sent to your Hub.");
      if (facts.unplaced) return make(SyncStatusKind::kPartial, u"Partial", u"Syncing, but not everything from your Hub fits in this Profile yet. Open Settings > Account for details.");
      return make(SyncStatusKind::kSynced, u"Synced", u"Synced. This Profile is up to date with your Hub.");
    case SyncStatusPhase::kChoose: break;  // (answered above, before the unlinked check)
    case SyncStatusPhase::kNeedsWindow: return make(SyncStatusKind::kWaiting, u"Waiting", u"Waiting for a window of this Profile to open, to bring in your Hub's library.");
    case SyncStatusPhase::kUpdateHub: return make(SyncStatusKind::kError, u"Error", u"Update Crescent Browser on your Hub Mac to sync this Mac.");
    case SyncStatusPhase::kError: return make(SyncStatusKind::kError, u"Error", u"Sync stopped. Open Settings > Account for details.");
    case SyncStatusPhase::kOff: break;
  }
  return SyncStatus{};
}

}  // namespace crescent
