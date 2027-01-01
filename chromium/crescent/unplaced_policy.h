// Copyright 2026 Crescent Authors. MIT License.
// What Settings says when a Profile that is syncing is NOT getting everything (docs/design/mac-to-mac-sync.md, section 14). Pure, no Chromium types, checked by mac_sync_smoke.
//
// An apply plan skips what the browser has no place for: a page under a Space the browser does not have (NO_PARENT), a place it cannot hold (NOT_REPRESENTED). Some of that is by design (Today tabs
// and splits are not synced), but a page, a folder, a Space or a Favorite of the Hub that is skipped round after round is a Profile that sends and receives and still looks "Up to date" (found on two
// real Macs, 2026-12-06: a Profile made with Add Profile on the Hub Mac and added on the other Mac never got the Hub's pin, and Settings said so nowhere). This names them.
#ifndef CRESCENT_UNPLACED_POLICY_H_
#define CRESCENT_UNPLACED_POLICY_H_

#include <iterator>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "crescent/computer_word.h"

namespace crescent::mac_sync {

// What the browser could not place, as the plan says it: the Hub node's type, the Hub Profile it is in, and the plan's reason.
struct SkippedThing {
  std::string profile, type, reason;
};

// A reason that means "this browser has no place for it", for a thing a person sees (not a text it refused, not a change the browser itself made meanwhile).
inline bool CountsAsUnplaced(const SkippedThing& skipped) {
  const bool person_sees_it = skipped.type == "pin" || skipped.type == "folder" || skipped.type == "space";
  return person_sees_it && (skipped.reason == "NO_PARENT" || skipped.reason == "NOT_REPRESENTED");
}

inline std::map<std::string, int> CountUnplaced(const std::vector<SkippedThing>& skipped) {
  std::map<std::string, int> counts;
  for (const SkippedThing& one : skipped) {
    if (CountsAsUnplaced(one)) ++counts[one.profile];
  }
  return counts;
}

// How many apply rounds in a row must skip something in a Profile before Settings says so: a page whose Space is made in the same round is skipped once and placed in the next.
constexpr int kUnplacedRoundsBeforeSaying = 2;

// Keeps the run of rounds per Profile. `rounds` is the caller's; `counts` is this round's. Returns the Profiles to say something about now (with the count of the latest round).
inline std::map<std::string, int> UpdateUnplaced(std::map<std::string, int>* rounds, const std::map<std::string, int>& counts) {
  for (auto it = rounds->begin(); it != rounds->end();) {
    it = counts.count(it->first) ? std::next(it) : rounds->erase(it);
  }
  std::map<std::string, int> to_say;
  for (const auto& [profile, count] : counts) {
    if (++(*rounds)[profile] >= kUnplacedRoundsBeforeSaying) to_say[profile] = count;
  }
  return to_say;
}

// The line for Settings. `from`: where it came from ("your Hub", "your phones or other Macs").
inline std::string UnplacedText(const std::string& profile_name, int count, const std::string& from) {
  const std::string what = count == 1 ? "1 page or folder" : std::to_string(count) + " pages or folders";
  return what + " from " + from + " could not be placed in " + (profile_name.empty() ? std::string("a Profile") : profile_name) + " on this " CRESCENT_COMPUTER ". The rest of it syncs.";
}

}  // namespace crescent::mac_sync

#endif  // CRESCENT_UNPLACED_POLICY_H_
