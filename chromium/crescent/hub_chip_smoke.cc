// Copyright 2026 Crescent Authors. MIT License.
// What the chip beside the sidebar toggle shows (sync_status_policy.h) and how many devices the Hub indicator counts (hub_presence_policy.h): nothing on a browser that does not sync, the sync
// status on a Mac that syncs through a Hub elsewhere, and on the Mac that is the Hub "Hub · N devices". The block between the markers also builds outside Chromium (tools/check-policy-smokes.sh).
#include <stdio.h>

#include <algorithm>
#include <string>
#include <vector>

#include "crescent/hub_presence_policy.h"
#include "crescent/sync_status_policy.h"

namespace {
int g_checks = 0, g_failures = 0;
void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}

// BEGIN hub-chip-smoke
namespace hp = crescent::hub_presence;
using crescent::HubService;
using crescent::SyncStatus;
using crescent::SyncStatusFacts;
using crescent::SyncStatusKind;
using crescent::SyncStatusPhase;

constexpr SyncStatusPhase kAllPhases[] = {SyncStatusPhase::kOff,     SyncStatusPhase::kWaiting,   SyncStatusPhase::kUpdateHub,   SyncStatusPhase::kChoose,
                                          SyncStatusPhase::kLinking, SyncStatusPhase::kSyncing,   SyncStatusPhase::kUpToDate,    SyncStatusPhase::kHubSilent,
                                          SyncStatusPhase::kNeedsWindow, SyncStatusPhase::kError};

std::string Ascii(const std::u16string& text) {
  std::string out;
  for (const char16_t c : text) out += c < 0x80 ? static_cast<char>(c) : '?';
  return out;
}
std::u16string Wide(const std::string& text) { return std::u16string(text.begin(), text.end()); }
bool Is(const SyncStatus& status, SyncStatusKind kind) { return status.kind == kind; }

// A Mac that has the Hub running, with `devices` connected to it.
SyncStatusFacts HubMac(int devices) {
  SyncStatusFacts f;
  f.hub_mac = true;
  f.hub_service = HubService::kOn;
  f.hub_devices = devices;
  return f;
}

// A browser that does not sync (no Hub, "Just this Mac", standalone) shows nothing at all, whatever else the facts hold.
void ChipNothing() {
  Check(Is(crescent::SyncStatusOf(SyncStatusFacts{}), SyncStatusKind::kHidden), "no facts: nothing");
  SyncStatusFacts off;
  off.phase = SyncStatusPhase::kOff;
  off.profile_linked = true;
  Check(Is(crescent::SyncStatusOf(off), SyncStatusKind::kHidden) && crescent::SyncStatusOf(off).word.empty() && crescent::SyncStatusOf(off).sentence.empty(), "sync never set up: nothing");
  // A count with no Hub behind it is not shown: only a Hub has devices.
  for (const HubService service : {HubService::kOff, HubService::kError}) {
    SyncStatusFacts f = off;
    f.hub_service = service;
    f.hub_devices = 4;
    Check(Is(crescent::SyncStatusOf(f), SyncStatusKind::kHidden), "devices without a Hub: nothing");
    Check(!crescent::IsHubMac(f), "a Hub that failed for phone sync alone is not what makes a Mac the Hub");
  }
  // Signed in to Crescent Cloud with nothing set up, or the Profile apart from a connection that is off: nothing.
  SyncStatusFacts cloud = off;
  cloud.cloud = true;
  Check(Is(crescent::SyncStatusOf(cloud), SyncStatusKind::kHidden), "Crescent Cloud, nothing set up: nothing");
}

// A Mac that syncs through a Hub elsewhere keeps the sync status it has had: the same words as before, and never the Hub indicator, even if a count were left over.
void ChipClient() {
  const std::vector<std::pair<SyncStatusPhase, std::u16string>> expected = {
      {SyncStatusPhase::kWaiting, u"Syncing"}, {SyncStatusPhase::kLinking, u"Syncing"},  {SyncStatusPhase::kSyncing, u"Syncing"},     {SyncStatusPhase::kUpToDate, u"Synced"},
      {SyncStatusPhase::kHubSilent, u"Offline"}, {SyncStatusPhase::kNeedsWindow, u"Waiting"}, {SyncStatusPhase::kChoose, u"Set up"},   {SyncStatusPhase::kError, u"Error"},
      {SyncStatusPhase::kUpdateHub, u"Error"}};
  for (const auto& [phase, word] : expected) {
    for (const bool cloud : {false, true}) {
      SyncStatusFacts f;
      f.phase = phase;
      f.profile_linked = true;
      f.cloud = cloud;
      f.hub_devices = 5;  // (not read: this Mac has no Hub)
      const SyncStatus status = crescent::SyncStatusOf(f);
      Check(status.word == word && !Is(status, SyncStatusKind::kHub) && !Is(status, SyncStatusKind::kHubDown), "client status " + Ascii(word));
      Check(status.word.find(u"Hub") == std::u16string::npos, "a client's word does not name a Hub: " + Ascii(word));
    }
  }
  SyncStatusFacts apart;
  apart.phase = SyncStatusPhase::kUpToDate;
  apart.profile_linked = false;
  Check(crescent::SyncStatusOf(apart).word == u"Not syncing", "a Profile apart from the connection still says so");
  SyncStatusFacts paused;
  paused.paused = true;
  Check(crescent::SyncStatusOf(paused).word == u"Paused", "a paused connection still says so");
  SyncStatusFacts removed;
  removed.phase = SyncStatusPhase::kError;
  removed.removed = true;
  Check(crescent::SyncStatusOf(removed).word == u"Not syncing", "a Mac the Hub removed still says so");
  // A Mac on Crescent Cloud is never the Hub, whatever the account's Hub record says: its status stays the sync status.
  SyncStatusFacts hosted = HubMac(2);
  hosted.cloud = true;
  hosted.phase = SyncStatusPhase::kUpToDate;
  hosted.profile_linked = true;
  Check(!crescent::IsHubMac(hosted) && crescent::SyncStatusOf(hosted).word == u"Synced", "Crescent Cloud: the sync status");
}

// The Mac that IS the Hub: "Hub · N devices", in place of any sync status.
void ChipHub() {
  Check(crescent::SyncStatusOf(HubMac(0)).word == u"Hub · No devices", "none: " + Ascii(crescent::SyncStatusOf(HubMac(0)).word));
  Check(crescent::SyncStatusOf(HubMac(1)).word == u"Hub · 1 device", "one");
  Check(crescent::SyncStatusOf(HubMac(2)).word == u"Hub · 2 devices", "two");
  Check(crescent::SyncStatusOf(HubMac(12)).word == u"Hub · 12 devices", "twelve");
  for (const int devices : {0, 1, 2, 3, 12}) {
    const SyncStatus status = crescent::SyncStatusOf(HubMac(devices));
    Check(Is(status, SyncStatusKind::kHub), "a Hub indicator");
    // The accessible name and the tooltip: "Hub, 3 devices connected".
    const std::u16string name = devices == 0 ? u"Hub, no devices connected" : devices == 1 ? u"Hub, 1 device connected" : u"Hub, " + Wide(std::to_string(devices)) + u" devices connected";
    Check(status.sentence == name, "the sentence for " + std::to_string(devices) + ": " + Ascii(status.sentence));
  }
  Check(crescent::SyncStatusOf(HubMac(-3)).word == u"Hub · No devices", "a count below zero is none");
  // Every sync phase, a Profile apart from the connection, a paused connection, a removed Mac: the Hub shows the indicator, never "Synced" or any other status.
  for (const SyncStatusPhase phase : kAllPhases) {
    for (int bits = 0; bits < 8; ++bits) {
      SyncStatusFacts f = HubMac(3);
      f.phase = phase;
      f.profile_linked = bits & 1;
      f.paused = bits & 2;
      f.removed = bits & 4;
      f.hub_silent = true;
      f.unsent = 2;
      f.unplaced = true;
      const SyncStatus status = crescent::SyncStatusOf(f);
      Check(Is(status, SyncStatusKind::kHub) && status.word == u"Hub · 3 devices", "the Hub has no sync status, whatever its phase says");
    }
  }
  // The Hub that phone sync turned on here, with no account: it is a Hub too. One that is starting says so; the account's Hub that does not run says it does not.
  SyncStatusFacts standalone;
  standalone.hub_service = HubService::kOn;
  standalone.hub_devices = 1;
  Check(crescent::IsHubMac(standalone) && crescent::SyncStatusOf(standalone).word == u"Hub · 1 device", "phone sync alone is a Hub");
  SyncStatusFacts starting;
  starting.hub_service = HubService::kStarting;
  starting.hub_devices = 7;  // (not claimed while it starts)
  Check(Is(crescent::SyncStatusOf(starting), SyncStatusKind::kHub) && crescent::SyncStatusOf(starting).word == u"Hub · Starting", "a Hub that is starting says so");
  Check(crescent::SyncStatusOf(starting).sentence.find(u"7") == std::u16string::npos, "and claims no devices");
  for (const HubService service : {HubService::kOff, HubService::kError}) {
    SyncStatusFacts down;
    down.hub_mac = true;
    down.hub_service = service;
    down.hub_devices = 7;
    const SyncStatus status = crescent::SyncStatusOf(down);
    Check(Is(status, SyncStatusKind::kHubDown) && status.word == u"Hub · Stopped", "an account's Hub that does not run says so, not 'No devices'");
    Check(status.sentence.find(u"can't sync") != std::u16string::npos && status.sentence.find(u"7") == std::u16string::npos, "and what that means for the other devices");
  }
  // The computer's word: a Mac's sentences as they were, a PC's on Windows; Crescent Cloud names the first computer instead of the Hub.
  SyncStatusFacts old_hub;
  old_hub.phase = SyncStatusPhase::kUpdateHub;
  old_hub.profile_linked = true;
  SyncStatusFacts on_cloud = old_hub;
  on_cloud.cloud = true;
#if defined(_WIN32)
  Check(crescent::SyncStatusOf(old_hub).sentence == u"Update Crescent Browser on your Hub computer to sync this PC.", "Windows: this PC and the Hub computer");
  Check(crescent::SyncStatusOf(on_cloud).sentence == u"Update Crescent Browser on your first computer to sync this PC.", "Windows on Crescent Cloud: the first computer");
#else
  Check(crescent::SyncStatusOf(old_hub).sentence == u"Update Crescent Browser on your Hub Mac to sync this Mac.", "this Mac and the Hub Mac");
  Check(crescent::SyncStatusOf(on_cloud).sentence == u"Update Crescent Browser on your first Mac to sync this Mac.", "on Crescent Cloud: the first Mac");
#endif
  // The words are one short line beside the icon.
  for (const int devices : {0, 1, 9, 10, 99}) Check(crescent::SyncStatusOf(HubMac(devices)).word.size() <= 18, "a short word");
}

// What waits for the person comes first on every kind of Mac, the Hub's included (it is an action to take, not a status): a move of the library to or from Crescent Cloud, a plan that ends.
void ChipNeeds() {
  for (const crescent::MoveNeed need : {crescent::MoveNeed::kKit, crescent::MoveNeed::kDisk, crescent::MoveNeed::kSignIn}) {
    for (const SyncStatusFacts& base : {SyncStatusFacts{}, HubMac(3)}) {
      SyncStatusFacts f = base;
      f.move = need;
      Check(Is(crescent::SyncStatusOf(f), SyncStatusKind::kError), "a move's wait comes before the Hub indicator");
    }
  }
  for (const crescent::PlanNeed need : {crescent::PlanNeed::kChoose, crescent::PlanNeed::kSpace, crescent::PlanNeed::kSignIn}) {
    SyncStatusFacts f = HubMac(3);
    f.plan = need;
    Check(Is(crescent::SyncStatusOf(f), SyncStatusKind::kError), "a plan's end comes before the Hub indicator");
  }
}

// How many devices count as connected: those that made a call the Hub counted in the last half minute; not the Hub's own device, not the Recovery Kit's key.
void PresenceCounts() {
  const int64_t now = 1'800'000'000'000;
  const int64_t window = hp::kConnectedWithinMs;
  Check(window == 30'000, "half a minute");
  Check(hp::IsConnected(now, now) && hp::IsConnected(now - 1, now) && hp::IsConnected(now - window, now), "seen now, just now, and at the edge");
  Check(!hp::IsConnected(now - window - 1, now) && !hp::IsConnected(now - 10 * 60 * 1000, now), "seen a moment ago and long ago");
  Check(!hp::IsConnected(0, now) && !hp::IsConnected(-5, now), "never seen");
  Check(hp::IsConnected(now + 5000, now) && !hp::IsConnected(now + window + 1, now), "a clock set back keeps a device only as far as the window");

  hp::Reading reading;
  reading.self = "hub";
  Check(hp::ConnectedNow(reading, now) == 0, "no devices");
  reading.devices = {{"hub", "member", now}};
  Check(hp::ConnectedNow(reading, now) == 0, "the Hub's own device does not count");
  reading.devices.push_back({"phone", "member", now - 2000});
  Check(hp::ConnectedNow(reading, now) == 1, "a phone");
  reading.devices.push_back({"mac", "member", now - 20'000});
  Check(hp::ConnectedNow(reading, now) == 2, "and a Mac");
  reading.devices.push_back({"old-ipad", "member", now - 3 * 60 * 1000});
  reading.devices.push_back({"never", "member", 0});
  Check(hp::ConnectedNow(reading, now) == 2, "devices not seen lately do not count");
  reading.devices.push_back({"kit", "recovery", now});
  Check(hp::ConnectedNow(reading, now) == 2, "the Recovery Kit's key is no device");
  // Devices come and go: the count follows the time, with no new answer from the Hub.
  Check(hp::ConnectedNow(reading, now + 15'000) == 1, "the Mac was last seen 35 s ago: gone; the phone 17 s ago: still here");
  Check(hp::ConnectedNow(reading, now + 40'000) == 0, "both gone");
  reading.devices[1].seen_ms = now + 40'000;
  Check(hp::ConnectedNow(reading, now + 41'000) == 1, "the phone calls again");
  // And the chip's words follow.
  SyncStatusFacts f = HubMac(hp::ConnectedNow(reading, now + 41'000));
  Check(crescent::SyncStatusOf(f).word == u"Hub · 1 device", "the indicator reads the count");
}
// The chip's room: the full word when it fits in the header, "Hub · N" only when it does not, and the sentence never shortened.
void ChipRoom() {
  // The rule: compact only when the room is known and smaller than what the full word needs.
  Check(!crescent::ChipIsCompact(0, 128) && !crescent::ChipIsCompact(-5, 128), "room not known yet: the full word");
  Check(crescent::ChipIsCompact(127, 128) && !crescent::ChipIsCompact(128, 128) && !crescent::ChipIsCompact(129, 128), "it fits when the room is the width it needs");
  Check(!crescent::ChipIsCompact(1, 0), "no word, no need");
  // The words, with `compact` off: exactly the status's own.
  for (const int devices : {0, 1, 2, 3, 12, 150}) {
    const SyncStatusFacts f = HubMac(devices);
    const SyncStatus status = crescent::SyncStatusOf(f);
    Check(crescent::ChipWord(f, status, false) == status.word, "not compact: the word as it is");
  }
  // Compact: the count alone, beside the icon.
  struct Case {
    int devices;
    std::u16string full, compact;
  };
  for (const Case& c : {Case{0, u"Hub · No devices", u"Hub · 0"}, Case{1, u"Hub · 1 device", u"Hub · 1"}, Case{2, u"Hub · 2 devices", u"Hub · 2"}, Case{3, u"Hub · 3 devices", u"Hub · 3"},
                        Case{12, u"Hub · 12 devices", u"Hub · 12"}, Case{150, u"Hub · 150 devices", u"Hub · 150"}, Case{-4, u"Hub · No devices", u"Hub · 0"}}) {
    const SyncStatusFacts f = HubMac(c.devices);
    const SyncStatus status = crescent::SyncStatusOf(f);
    Check(status.word == c.full, "the full word: " + Ascii(status.word));
    Check(crescent::ChipWord(f, status, true) == c.compact, "the short word: " + Ascii(crescent::ChipWord(f, status, true)));
    // The tooltip and the accessible name keep the whole sentence either way: ChipWord does not touch it, and it is never the short word.
    Check(status.sentence.find(u"connected") != std::u16string::npos && status.sentence.find(u"Hub, ") == 0, "the sentence stays whole: " + Ascii(status.sentence));
    Check(crescent::ChipWord(f, status, true).size() < status.word.size(), "shorter than the full word");
  }
  // Every count: the short word is "Hub · " and the digits, and never longer than the full one.
  for (int devices = 0; devices <= 300; ++devices) {
    const SyncStatusFacts f = HubMac(devices);
    const SyncStatus status = crescent::SyncStatusOf(f);
    const std::u16string word = crescent::ChipWord(f, status, true);
    Check(word == u"Hub · " + Wide(std::to_string(devices)) && word.size() <= status.word.size(), "short for " + std::to_string(devices));
  }
  // A Hub that is starting, or an account's Hub that is not running: "Hub", the icon and the sentence say the rest.
  SyncStatusFacts starting;
  starting.hub_service = HubService::kStarting;
  Check(crescent::ChipWord(starting, crescent::SyncStatusOf(starting), true) == u"Hub", "starting, compact");
  Check(crescent::ChipWord(starting, crescent::SyncStatusOf(starting), false) == u"Hub · Starting", "starting, full");
  for (const HubService service : {HubService::kOff, HubService::kError}) {
    SyncStatusFacts down;
    down.hub_mac = true;
    down.hub_service = service;
    const SyncStatus status = crescent::SyncStatusOf(down);
    Check(crescent::ChipWord(down, status, true) == u"Hub" && crescent::ChipWord(down, status, false) == u"Hub · Stopped", "stopped");
    Check(status.sentence.find(u"not running") != std::u16string::npos, "and its sentence says it");
  }
  // Every other word is short already, and what waits for the person is never shortened: a Hub Mac with a move waiting says "Save Kit" in full, whatever the room.
  for (const SyncStatusPhase phase : kAllPhases) {
    SyncStatusFacts f;
    f.phase = phase;
    f.profile_linked = true;
    for (const bool compact : {false, true}) Check(crescent::ChipWord(f, crescent::SyncStatusOf(f), compact) == crescent::SyncStatusOf(f).word, "a sync status is as it is");
  }
  for (const crescent::MoveNeed need : {crescent::MoveNeed::kKit, crescent::MoveNeed::kDisk, crescent::MoveNeed::kSignIn}) {
    SyncStatusFacts f = HubMac(3);
    f.move = need;
    for (const bool compact : {false, true}) Check(crescent::ChipWord(f, crescent::SyncStatusOf(f), compact) == crescent::SyncStatusOf(f).word && Is(crescent::SyncStatusOf(f), SyncStatusKind::kError), "a need is as it is");
  }
  // At the default sidebar width. The chip is the icon (16) with its padding (6 + 3 + 6) and the word. Measured in the system font at 12 points, "Hub · No devices", "Hub · 1 device", "Hub · 3 devices" and
  // "Hub · 12 devices" are 97, 80, 88 and 94 points wide and the short words "Hub · 0", "Hub · 1", "Hub · 3" and "Hub · 12" 42, 40, 42 and 47, so the chip needs 128, 111, 119 and 125 points in full and 73, 71,
  // 73 and 78 short. The window buttons and the toggle leave the chip about 110 points in a default-width sidebar ("Hub · No de…", 108 points, was seen to fit there and "Hub · No dev…", 113, not): every
  // full word is too wide, and every short one fits with room to spare.
  constexpr int kChrome = 31;
  const struct {
    int devices, full, compact;
  } kMeasured[] = {{0, 97, 42}, {1, 80, 40}, {3, 88, 42}, {12, 94, 47}};
  constexpr int kDefaultRoom = 110;
  for (const auto& m : kMeasured) {
    Check(crescent::ChipIsCompact(kDefaultRoom, kChrome + m.full), "at the default width " + std::to_string(m.devices) + " devices need the short word");
    Check(!crescent::ChipIsCompact(kDefaultRoom, kChrome + m.compact), "and the short word fits");
    // A sidebar dragged wider than that has room for the whole word.
    Check(!crescent::ChipIsCompact(kChrome + m.full + 20, kChrome + m.full), "wide enough: in full");
  }
}

// END hub-chip-smoke

}  // namespace

int main() {
  ChipNothing();
  ChipClient();
  ChipHub();
  ChipNeeds();
  PresenceCounts();
  ChipRoom();
  printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
