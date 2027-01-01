// Copyright 2026 Crescent Authors. MIT License.
// The chip beside the sidebar toggle (prism_views.cc), one of three things:
//  - nothing, on a browser that does not sync (no Hub, "Just this Mac", standalone);
//  - the sync status, on a Mac that syncs through a Hub elsewhere (another Mac, or Crescent Cloud): a cloud and one short word saying how the Profile in the window syncs;
//  - the Hub indicator, on the Mac that IS the Hub: a small Hub icon and "Hub · 3 devices", the other devices connected to this Hub right now. That Mac syncs with no one, so it has no sync status.
// Pure: the facts are read from MacSync, DesktopSyncJoin, CloudAccount, PhoneSync and HubPresence by the view; this decides the word, the sentence for the tooltip and the accessible name, and whether
// the chip shows at all. Tested in hub_chip_smoke (which tools/check-policy-smokes.sh also builds without Chromium) and in sidebar_policy_smoke (SYNC_STATUS_PASS).
#pragma once

#include <algorithm>
#include <string>
#include <utility>

#include "crescent/computer_word.h"

namespace crescent {

// MacSync's phase (mac_sync.h: View::Phase), copied so this header needs no browser types.
enum class SyncStatusPhase { kOff, kWaiting, kUpdateHub, kChoose, kLinking, kSyncing, kUpToDate, kHubSilent, kNeedsWindow, kError };

// A move of the library to or from Crescent Cloud that waits for the person (hosted_move_text.h: NeedFor).
enum class MoveNeed { kNone, kKit, kDisk, kSignIn };

// A Crescent Cloud plan that ends and waits for the person while the browser can still be used (plan_end_text.h: NeedFor).
enum class PlanNeed { kNone, kChoose, kSpace, kSignIn };

// The Hub service this Mac runs (phone_sync.h: View::Kind), copied. It is on whenever the Hub is on this Mac, with or without an account: phone sync turned on in Settings makes the Mac a Hub too.
enum class HubService { kOff, kStarting, kOn, kError };

struct SyncStatusFacts {
  bool cloud = false;          // this Mac syncs through Crescent Cloud, not a Hub: the sentences say so
  bool hub_mac = false;        // the account's Hub is on this Mac (CloudAccount::HostsHubHere): it publishes the Profile to the other computers and the phones
  HubService hub_service = HubService::kOff;  // the Hub this Mac runs now, if any
  int hub_devices = 0;         // the other devices connected to that Hub right now (hub_presence_policy.h: ConnectedNow), only read while it is on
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

// kHub and kHubDown are the Hub indicator (the view draws the Hub icon for them, the cloud for the others); kHubDown is a Hub that is owed here and does not run.
enum class SyncStatusKind { kHidden, kNotSyncing, kSynced, kSyncing, kOffline, kPaused, kError, kSetUp, kWaiting, kPartial, kHub, kHubDown };

struct SyncStatus {
  SyncStatusKind kind = SyncStatusKind::kHidden;
  std::u16string word;      // one short word beside the cloud ("" when hidden)
  std::u16string sentence;  // the tooltip and the accessible name
};

// Whether this Mac is the Hub: the account's Hub is on it, or its own Hub service runs or starts (phone sync turned on here). A Mac on Crescent Cloud is not: its library is on Crescent Cloud.
inline bool IsHubMac(const SyncStatusFacts& facts) {
  return !facts.cloud && (facts.hub_mac || facts.hub_service == HubService::kOn || facts.hub_service == HubService::kStarting);
}

// The Hub's count as words: "No devices", "1 device", "3 devices"; `lower` for the middle of a sentence ("no devices").
inline std::u16string HubDevicesWords(int devices, bool lower) {
  if (devices <= 0) return lower ? u"no devices" : u"No devices";
  const std::string digits = std::to_string(devices);
  return std::u16string(digits.begin(), digits.end()) + (devices == 1 ? u" device" : u" devices");
}

// The Hub indicator: "Hub · 3 devices" and, for the tooltip and the accessible name, "Hub, 3 devices connected". The count is the devices connected right now, as far as the Hub can say
// (hub_presence_policy.h). A Hub that is starting says so; one that is owed here and does not run says that other devices cannot sync (they would otherwise read "No devices" as "nobody is using it").
inline SyncStatus HubIndicatorOf(const SyncStatusFacts& facts) {
  switch (facts.hub_service) {
    case HubService::kOn:
      return {SyncStatusKind::kHub, u"Hub · " + HubDevicesWords(facts.hub_devices, false), u"Hub, " + HubDevicesWords(facts.hub_devices, true) + u" connected"};
    case HubService::kStarting:
      return {SyncStatusKind::kHub, u"Hub · Starting", u"Hub, starting. Your other devices can sync with this " CRESCENT_COMPUTER " in a moment."};
    case HubService::kOff:
    case HubService::kError:
      break;
  }
  return {SyncStatusKind::kHubDown, u"Hub · Stopped", u"Hub, not running on this " CRESCENT_COMPUTER ", so your other devices can't sync with it. Open Settings > Account for details."};
}

// A Mac that never set sync up shows nothing (a "Not syncing" on every window of someone who does not use sync would be noise); once sync is set up on this Mac, a Profile that is not part of it says "Not syncing".
// The Hub's not answering is "Offline" (Settings > Account says "Your Hub isn't answering"). The Mac that is the Hub shows the Hub indicator in place of any sync status.
inline SyncStatus SyncStatusOf(const SyncStatusFacts& facts) {
  auto make = [&facts](SyncStatusKind kind, const char16_t* word, const char16_t* sentence) {
    SyncStatus status{kind, word, sentence};
    if (facts.cloud) {
      // The longer name first, so that "your Hub Mac" is not read as "your Hub".
      for (const auto& [from, to] : {std::pair<std::u16string, std::u16string>{u"your " CRESCENT_HUB_COMPUTER, u"your first " CRESCENT_PEER},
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
      return {SyncStatusKind::kError, u"Disk full", u"Moving your library needs more free space on this " CRESCENT_COMPUTER ". Open Settings > Account."};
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
  if (IsHubMac(facts)) return HubIndicatorOf(facts);
  if (facts.paused) return make(SyncStatusKind::kPaused, u"Paused", u"Sync with your Hub is paused. Open Settings > Account to resume.");
  if (facts.phase == SyncStatusPhase::kOff) return SyncStatus{};  // sync is not set up on this Mac
  if (facts.removed) return make(SyncStatusKind::kNotSyncing, u"Not syncing", u"Your Hub removed this " CRESCENT_COMPUTER ". Nothing was deleted here; open Settings > Account to sign in again.");
  // The choice that sets this Mac up comes first: until it is made no Profile is linked yet, and "Not syncing" would tell the person the choice they are being asked for is not needed.
  if (facts.phase == SyncStatusPhase::kChoose) return make(SyncStatusKind::kSetUp, u"Set up", u"This " CRESCENT_COMPUTER " needs one choice before it syncs. Open Settings > Account.");
  if (!facts.profile_linked) return make(SyncStatusKind::kNotSyncing, u"Not syncing", u"This Profile stays on this " CRESCENT_COMPUTER "; it is not part of your Hub.");
  // The library moved to a computer this Mac cannot reach: that is what is said, whatever the old place does or answers. A click opens Settings > Account, where Try Again is.
  if (!facts.moved_waiting.empty()) return SyncStatus{SyncStatusKind::kOffline, u"Offline", facts.moved_waiting};
  switch (facts.phase) {
    case SyncStatusPhase::kWaiting: return make(SyncStatusKind::kSyncing, u"Syncing", u"Syncing. Waiting for your Hub's first answer.");
    case SyncStatusPhase::kLinking:
    case SyncStatusPhase::kSyncing: return make(SyncStatusKind::kSyncing, u"Syncing", u"Syncing with your Hub.");
    case SyncStatusPhase::kHubSilent: return make(SyncStatusKind::kOffline, u"Offline", u"Offline. Your Hub isn't answering. Changes on this " CRESCENT_COMPUTER " sync when it does.");
    case SyncStatusPhase::kUpToDate:
      if (facts.hub_silent) return make(SyncStatusKind::kOffline, u"Offline", u"Offline. Your Hub isn't answering. Changes on this " CRESCENT_COMPUTER " sync when it does.");
      if (facts.unsent > 0) return make(SyncStatusKind::kSyncing, u"Syncing", u"Syncing. Changes on this " CRESCENT_COMPUTER " are waiting to be sent to your Hub.");
      if (facts.unplaced) return make(SyncStatusKind::kPartial, u"Partial", u"Syncing, but not everything from your Hub fits in this Profile yet. Open Settings > Account for details.");
      return make(SyncStatusKind::kSynced, u"Synced", u"Synced. This Profile is up to date with your Hub.");
    case SyncStatusPhase::kChoose: break;  // (answered above, before the unlinked check)
    case SyncStatusPhase::kNeedsWindow: return make(SyncStatusKind::kWaiting, u"Waiting", u"Waiting for a window of this Profile to open, to bring in your Hub's library.");
    case SyncStatusPhase::kUpdateHub: return make(SyncStatusKind::kError, u"Error", u"Update Crescent Browser on your " CRESCENT_HUB_COMPUTER " to sync this " CRESCENT_COMPUTER ".");
    case SyncStatusPhase::kError: return make(SyncStatusKind::kError, u"Error", u"Sync stopped. Open Settings > Account for details.");
    case SyncStatusPhase::kOff: break;
  }
  return SyncStatus{};
}

// The chip sits in the sidebar's header, right of the toggle, and may take everything from there to the sidebar's edge. `room` is that width in points (0: the header has not been laid out yet, so the
// full word is shown) and `full_width` what the chip needs to show the status's full word, icon and padding included. The chip is compact when the full word does not fit in the room. At the default
// sidebar width the window buttons and the toggle leave the chip about 110 points; "Hub · No devices" needs about 128, "Hub · 3 devices" about 119.
inline bool ChipIsCompact(int room, int full_width) { return room > 0 && full_width > room; }

// What the chip writes: the status's word, or, when `compact`, its short form. "Hub · 3 devices" is "Hub · 3" and "Hub · No devices" is "Hub · 0" (the count alone, still beside the Hub icon). A Hub that is
// starting or not running is "Hub": the icon says which (dimmed, with a dot, when it is not running) and the tooltip says it whole. Every other word ("Synced", "Offline", "Save Kit", …) is short already.
// `facts` are the ones `status` was made from. The tooltip and the accessible name are the status's sentence, never shortened.
inline std::u16string ChipWord(const SyncStatusFacts& facts, const SyncStatus& status, bool compact) {
  if (!compact) return status.word;
  switch (status.kind) {
    case SyncStatusKind::kHub: {
      if (facts.hub_service != HubService::kOn) return u"Hub";  // starting
      const std::string digits = std::to_string(std::max(0, facts.hub_devices));
      return u"Hub · " + std::u16string(digits.begin(), digits.end());
    }
    case SyncStatusKind::kHubDown: return u"Hub";
    default: return status.word;
  }
}

}  // namespace crescent
