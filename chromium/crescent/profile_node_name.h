// Copyright 2026 Crescent Authors. MIT License.
// The name a Profile's node has in what the browser publishes. One definition, no dependencies, for the collector (phone_sync_collect.cc: AppendProfile) and for the Hub link's seed
// (hub_link_policy.h: SeedBrowserText), so that the form the seed keeps for a Profile is the one the collector will report for it, blank names included.
#ifndef CRESCENT_PROFILE_NODE_NAME_H_
#define CRESCENT_PROFILE_NODE_NAME_H_

#include <string>

namespace crescent::phone_sync {

// Whether a name is empty or only spaces, tabs and newlines: no name at all, as far as the Profile's node is concerned.
inline bool BlankName(const std::string& name) {
  for (char c : name) {
    if (c != ' ' && c != '\t' && c != '\n') return false;
  }
  return true;
}

// The Profile's name as its node carries it: "Profile" for one with no name.
inline std::string ProfileNodeName(const std::string& name) { return BlankName(name) ? "Profile" : name; }

}  // namespace crescent::phone_sync

#endif  // CRESCENT_PROFILE_NODE_NAME_H_
