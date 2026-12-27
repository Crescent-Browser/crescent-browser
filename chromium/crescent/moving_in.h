// Copyright 2026 Crescent Authors. MIT License.
// Pages and folders that are being moved into this Profile from another one (space_menu.cc: StartRowMove), so that at every moment the disk alone says what is true of a move: not begun, both sides kept, or done.
//
// The Profile that receives them notes the move in its own preferences (kMovingInPref) before anything is made: which Profile they come from, and for each page and folder the id it gets here and the one it has there.
// The note has one of two states. NOT ARRIVED: the old Profile has everything, and what is here under the new ids does not count (the move is under way, or it was taken back). ARRIVED: written together with the pages
// themselves and their places, in one write; from then on the old Profile may let go of its own. The note goes when the old Profile's files say so too, or when nothing here holds a page of a move that was taken back.
//
// A note of an earlier run that says "not arrived" is no proof by itself: these preferences may be a copy from before the end of a move, and the old Profile is long rid of the pages. So a page is only taken away here
// when the old Profile's own file is seen to have it still, unchanged, and nobody has used the one here; else it stays, and is in both Profiles. An "arrived" one ends nothing: both stay. A note that is not whole is
// dropped, and nothing is taken away for it. (A version from before this ignores the notes: after a kill in the middle of a move it leaves both.)
// Pure rules (base only), unit-tested in phone_sync_collect_smoke.
#ifndef CRESCENT_MOVING_IN_H_
#define CRESCENT_MOVING_IN_H_

#include <algorithm>
#include <cstddef>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/json/json_reader.h"
#include "base/strings/utf_string_conversions.h"
#include "base/values.h"
#include "crescent/kept_pins.h"
#include "crescent/workspace_registry.h"

namespace crescent {

// A folder can hold thousands of pages: beyond this many ids nothing is noted of the rest (after a kill those are in both Profiles). And no more notes than this are kept: the oldest goes.
inline constexpr size_t kMaxMovingInIds = 2000;
inline constexpr size_t kMaxMovingIn = 16;

struct MovingIn {
  std::string id;    // the move's own
  std::string from;  // the folder of the Profile they come from
  bool arrived = false;
  std::map<std::string, std::string> pages, folders;  // the id here -> the id there
};

inline base::ListValue WriteMovingIn(const std::vector<MovingIn>& moves) {
  base::ListValue out;
  for (size_t i = moves.size() > kMaxMovingIn ? moves.size() - kMaxMovingIn : 0; i < moves.size(); ++i) {
    const MovingIn& move = moves[i];
    base::DictValue entry;
    entry.Set("id", move.id);
    entry.Set("from", move.from);
    entry.Set("arrived", move.arrived);
    size_t room = kMaxMovingInIds;
    const auto write = [&](const char* key, const std::map<std::string, std::string>& ids) {
      base::DictValue dict;
      for (const auto& [here, there] : ids) {
        if (room == 0) break;
        --room;
        dict.Set(here, there);
      }
      if (!dict.empty()) entry.Set(key, std::move(dict));
    };
    write("folders", move.folders);
    write("pages", move.pages);
    out.Append(std::move(entry));
  }
  return out;
}

// The notes that are whole. One that is not (no id, no Profile, no state, ids that are no text) is left out: nothing is done for it, and the next write drops it.
inline std::vector<MovingIn> ReadMovingIn(const base::ListValue& list) {
  std::vector<MovingIn> out;
  for (const base::Value& value : list) {
    const base::DictValue* entry = value.GetIfDict();
    const std::string* id = entry ? entry->FindString("id") : nullptr;
    const std::string* from = entry ? entry->FindString("from") : nullptr;
    const std::optional<bool> arrived = entry ? entry->FindBool("arrived") : std::nullopt;
    if (!id || id->empty() || !from || from->empty() || !arrived) continue;
    MovingIn move{*id, *from, *arrived, {}, {}};
    bool whole = true;
    const auto read = [&](const char* key, std::map<std::string, std::string>* ids) {
      const base::Value* found = entry->Find(key);
      if (!found) return;
      if (!found->is_dict()) {
        whole = false;
        return;
      }
      for (const auto [here, there] : found->GetDict()) {
        if (here.empty() || !there.is_string() || there.GetString().empty() || there.GetString() == here) whole = false;
        else ids->emplace(here, there.GetString());
      }
    };
    read("pages", &move.pages);
    read("folders", &move.folders);
    if (whole && (!move.pages.empty() || !move.folders.empty())) out.push_back(std::move(move));
  }
  return out;
}

// The ids here that do not count: no send tells the Hub of them (phone_sync_collect.h: CollectedProfile::arriving).
inline std::set<std::string> NotArrived(const std::vector<MovingIn>& moves) {
  std::set<std::string> out;
  for (const MovingIn& move : moves) {
    if (move.arrived) continue;
    for (const auto& [here, there] : move.pages) out.insert(here);
    for (const auto& [here, there] : move.folders) out.insert(here);
  }
  return out;
}

// What the old Profile's Preferences file is seen to have: its kept pins and its folders (id -> name). Nothing when the file cannot be read as preferences.
struct OldProfileOnDisk {
  std::map<std::string, RetainedPin> pins;
  std::map<std::string, std::string> folders;
};
inline std::optional<OldProfileOnDisk> ReadOldProfile(std::string_view preferences) {
  const std::optional<base::DictValue> parsed = base::JSONReader::ReadDict(preferences, base::JSON_PARSE_CHROMIUM_EXTENSIONS);
  const base::DictValue* crescent = parsed ? parsed->FindDict("crescent") : nullptr;
  if (!crescent) return std::nullopt;
  OldProfileOnDisk out;
  if (const base::ListValue* kept = crescent->FindList("kept_pins"))
    for (RetainedPin& pin : DecodeKeptPins(*kept)) out.pins.emplace(pin.identity, pin);
  const base::DictValue* folders = crescent->FindDict("sidebar_folders");
  if (const base::ListValue* records = folders ? folders->FindList("folders") : nullptr) {
    for (const base::Value& record : *records) {
      const base::DictValue* folder = record.GetIfDict();
      const std::string* id = folder ? folder->FindString("id") : nullptr;
      const std::string* name = folder ? folder->FindString("name") : nullptr;
      if (id && name) out.folders.emplace(*id, *name);
    }
  }
  return out;
}

// A page here as it is now, to be compared with the one it was made from. `went_elsewhere`: its tab shows another page than the one it was made with.
struct MovedInPage {
  std::string url, name, emoji;
  bool went_elsewhere = false;
};

// What a start does about a note of an earlier run that says "not arrived": what goes again here (`pages`, `folders`: ids here). Everything else of it stays, and is this Profile's from now on. (A folder that is not empty
// once the pages have gone stays too: the one who removes it looks.)
struct LeftOver {
  std::set<std::string> pages, folders;
};
inline LeftOver WhatGoesAgain(const MovingIn& move, const std::optional<OldProfileOnDisk>& old, const std::map<std::string, MovedInPage>& here, const std::map<std::string, std::string>& folders_here) {
  LeftOver out;
  if (move.arrived || !old) return out;
  for (const auto& [id, there] : move.pages) {
    const auto theirs = old->pins.find(there);
    if (theirs == old->pins.end()) continue;  // (a Today tab is in no list, and a pin that is not there may be here alone)
    const auto mine = here.find(id);
    if (mine != here.end()) {
      const MovedInPage& page = mine->second;
      if (page.went_elsewhere || page.url != theirs->second.url || page.name != base::UTF16ToUTF8(theirs->second.name) || page.emoji != base::UTF16ToUTF8(theirs->second.emoji)) continue;
    }
    out.pages.insert(id);  // (also one that nothing here shows: a closed window's session may still have it)
  }
  for (const auto& [id, there] : move.folders) {
    const auto theirs = old->folders.find(there);
    const auto mine = folders_here.find(id);
    if (theirs != old->folders.end() && (mine == folders_here.end() || mine->second == theirs->second)) out.folders.insert(id);
  }
  return out;
}

// Whether a move that this run took back had made this page in the Profile (its path): a window of the Profile that is brought back later in the run leaves it out (chromium/patches/0004: session_restore.cc), whatever
// its session still says. (space_menu.cc)
bool IsCalledOff(const std::string& profile, const std::string& identity);

}  // namespace crescent

#endif  // CRESCENT_MOVING_IN_H_
