// Copyright 2026 Crescent Authors. MIT License.
// The order of the whole Space row as a person's computers share it (SPEC 6.13: the `order.spaces` record; look_sync_browser.cc). Each computer keeps its own list of keys
// (space_row_order_policy.h: the Profile's folder and the Space's id there); the record names the library's nodes instead, so that it says the same on every computer:
//   "<profile>"           the one icon of a Profile whose Spaces were not in the list
//   "<profile>.<space>"   a Space
// each part being the first 12 hex digits of SHA-256 of the node's id. Pure; tested in sidebar_policy_smoke (SPACE_ROW_SHARED_PASS).
#pragma once

#include <algorithm>
#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "crescent/space_row_order_policy.h"

namespace crescent {

inline constexpr size_t kSharedRowPart = 12;
inline constexpr size_t kMaxSharedRow = 140;  // (a record holds at most 4096 bytes)
// A Space the record names that is not known here yet (its Profile is not loaded, or it has not arrived): its place is kept as "<folder>/~<space>", which a Profile that is not loaded shows its icon at, and
// becomes the Space's own key once the Space is known (SettleSharedRowKeys).
inline constexpr char kUnsettledSpace = '~';

// What this computer knows of the library's Profiles: the folder of each and its part, and for the Spaces of the loaded ones their id here and their part.
struct SharedRowProfile {
  std::string folder, part;
  std::map<std::string, std::string> spaces;  // id here -> part
  bool loaded = false;
};
// The part of the Space with this id here, also of a Profile that is not loaded.
using SharedRowPartOf = std::function<std::string(const SharedRowProfile& profile, const std::string& space)>;

inline bool IsSharedRowPart(std::string_view part) {
  return part.size() == kSharedRowPart && std::ranges::all_of(part, [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}
struct SharedRowEntry {
  std::string profile, space;
};
inline std::optional<SharedRowEntry> ParseSharedRowEntry(std::string_view entry) {
  const size_t dot = entry.find('.');
  if (!IsSharedRowPart(entry.substr(0, dot))) return std::nullopt;
  if (dot == std::string_view::npos) return SharedRowEntry{std::string(entry), std::string()};
  if (!IsSharedRowPart(entry.substr(dot + 1))) return std::nullopt;
  return SharedRowEntry{std::string(entry.substr(0, dot)), std::string(entry.substr(dot + 1))};
}
// The record is untrusted input: what is an entry of it, each once.
inline std::vector<std::string> CleanSharedRow(const std::vector<std::string>& entries) {
  std::set<std::string> seen;
  std::vector<std::string> out;
  for (const std::string& entry : entries) {
    if (out.size() < kMaxSharedRow && ParseSharedRowEntry(entry) && seen.insert(entry).second) out.push_back(entry);
  }
  return out;
}

// `ordered` with the entries of `before` that `keep` names put back, each behind what came before it there (at the front when nothing did).
inline std::vector<std::string> WithTheirPlaces(std::vector<std::string> ordered, const std::vector<std::string>& before, const std::function<bool(const std::string&)>& keep) {
  std::string after;
  for (const std::string& entry : before) {
    if (std::ranges::find(ordered, entry) == ordered.end()) {
      if (!keep(entry)) continue;  // (gone: what follows it goes behind what came before it)
      const auto at = after.empty() ? ordered.end() : std::ranges::find(ordered, after);
      ordered.insert(at == ordered.end() ? ordered.begin() : at + 1, entry);
    }
    after = entry;
  }
  return ordered;
}

// This computer's list as the record says it. Left out: what is no Profile of the library (it is this computer's alone).
inline std::vector<std::string> SharedRowOf(const std::vector<std::string>& saved, const std::vector<SharedRowProfile>& profiles, const SharedRowPartOf& part_of) {
  std::vector<std::string> out;
  for (const std::string& key : saved) {
    const auto item = ParseSpaceRowKey(key);
    if (!item) continue;
    const auto profile = std::ranges::find(profiles, item->profile, &SharedRowProfile::folder);
    if (profile == profiles.end()) continue;
    std::string entry = profile->part;
    if (!item->space.empty()) entry += "." + (item->space.front() == kUnsettledSpace ? item->space.substr(1) : part_of(*profile, item->space));
    out.push_back(std::move(entry));
  }
  return CleanSharedRow(out);
}

// The record to write: this computer's order, with the Profiles it does not have where the record had them.
inline std::vector<std::string> SharedRowToSend(const std::vector<std::string>& mine, const std::vector<std::string>& record, const std::vector<SharedRowProfile>& profiles) {
  return CleanSharedRow(WithTheirPlaces(mine, CleanSharedRow(record), [&](const std::string& entry) {
    return std::ranges::find(profiles, ParseSharedRowEntry(entry)->profile, &SharedRowProfile::part) == profiles.end();
  }));
}

// The list to save here so that the row is as the record says. What is this computer's alone keeps its place.
inline std::vector<std::string> RowFromShared(const std::vector<std::string>& record, const std::vector<std::string>& saved, const std::vector<SharedRowProfile>& profiles, const SharedRowPartOf& part_of) {
  std::vector<std::string> out;
  for (const std::string& entry : CleanSharedRow(record)) {
    const SharedRowEntry read = *ParseSharedRowEntry(entry);
    const auto profile = std::ranges::find(profiles, read.profile, &SharedRowProfile::part);
    if (profile == profiles.end()) continue;
    std::string key = profile->folder;
    if (!read.space.empty()) {
      std::string space = kUnsettledSpace + read.space;
      for (const auto& [id, part] : profile->spaces) {
        if (part == read.space) space = id;
      }
      // (a Profile that is not loaded: the Spaces it had a place for are known by the list)
      for (const std::string& had : saved) {
        const auto item = ParseSpaceRowKey(had);
        if (item && item->profile == profile->folder && !item->space.empty() && item->space.front() != kUnsettledSpace && part_of(*profile, item->space) == read.space) space = item->space;
      }
      key += "/" + space;
    }
    if (std::ranges::find(out, key) == out.end()) out.push_back(std::move(key));
  }
  return WithTheirPlaces(std::move(out), saved, [&](const std::string& key) {
    const auto item = ParseSpaceRowKey(key);
    return item && std::ranges::find(profiles, item->profile, &SharedRowProfile::folder) == profiles.end();
  });
}

// The list a drag leaves (PlanSpaceRowDrop keeps the Spaces that are known here), with the places that `saved` keeps for Spaces that are not known yet: the record would lose them with the next order
// this computer sends.
inline std::vector<std::string> WithUnsettledPlaces(std::vector<std::string> keys, const std::vector<std::string>& saved) {
  return WithTheirPlaces(std::move(keys), saved, [](const std::string& key) {
    const auto item = ParseSpaceRowKey(key);
    return item && !item->space.empty() && item->space.front() == kUnsettledSpace;
  });
}

// The list with each place that was kept for a Space given to it, now that it is known.
inline std::vector<std::string> SettleSharedRowKeys(const std::vector<std::string>& saved, const std::vector<SharedRowProfile>& profiles) {
  std::vector<std::string> out;
  for (const std::string& key : saved) {
    std::string settled = key;
    const auto item = ParseSpaceRowKey(key);
    if (item && !item->space.empty() && item->space.front() == kUnsettledSpace) {
      if (const auto profile = std::ranges::find(profiles, item->profile, &SharedRowProfile::folder); profile != profiles.end()) {
        for (const auto& [id, part] : profile->spaces) {
          if (part == item->space.substr(1)) settled = item->profile + "/" + id;
        }
      }
    }
    if (std::ranges::find(out, settled) == out.end()) out.push_back(std::move(settled));
  }
  return out;
}

}  // namespace crescent
