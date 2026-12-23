// Copyright 2026 Crescent Authors. MIT License.
// The pins a Profile keeps, across restarts (crescent/window_pins.h: RetainedProfilePins).
//
// The kept pins are what the Profile has pinned, whatever its windows show; a pin leaves them only when the person, or a command made for them, removes it. Held in memory
// alone that lasted until the browser quit: the next start rebuilt the list from the windows session restore brought back, so a restore that brought back only some of them
// (a damaged or cut-short session, the window with the pins closed before quitting) read as the person having unpinned the rest, and sync trashed them on every device.
// Fewer than the mass-removal threshold went without a question. So the list is also written to the Profile's preferences, and a pin that was in it at the start and is in
// no window stays the Profile's until it is removed here; once the windows are back it is put back into them (window_pins.cc: PutBackKeptPins).
#pragma once

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "base/values.h"
#include "crescent/window_pins.h"

namespace crescent {

// The list as the preference has it (kKeptPinsPref), in the pins' order. A split view is not kept: its id is a window's, which the next start does not have.
inline base::ListValue EncodeKeptPins(const std::vector<RetainedPin>& pins) {
  base::ListValue out;
  for (const RetainedPin& pin : pins) {
    base::DictValue value;
    value.Set("id", pin.identity);
    value.Set("url", pin.url);
    const auto text = [&value](const char* key, const std::string& field) {
      if (!field.empty()) value.Set(key, field);
    };
    text("space", pin.space);
    text("folder", pin.folder);
    text("title", pin.title);
    text("name", base::UTF16ToUTF8(pin.name));
    text("emoji", base::UTF16ToUTF8(pin.emoji));
    // Milliseconds as text: a number in a preference is a double.
    if (pin.added_ms != 0) value.Set("added", base::NumberToString(pin.added_ms));
    if (pin.snooze_until_ms != 0) value.Set("snooze", base::NumberToString(pin.snooze_until_ms));
    if (pin.favorite) value.Set("favorite", true);
    out.Append(std::move(value));
  }
  return out;
}

// What a saved list says. An entry without an identity or an address says nothing and is left out.
inline std::vector<RetainedPin> DecodeKeptPins(const base::ListValue& list) {
  std::vector<RetainedPin> out;
  std::set<std::string> seen;
  for (const base::Value& entry : list) {
    const base::DictValue* value = entry.GetIfDict();
    if (!value) continue;
    const auto text = [value](const char* key) {
      const std::string* field = value->FindString(key);
      return field ? *field : std::string();
    };
    const auto number = [&text](const char* key) {
      int64_t n = 0;
      return base::StringToInt64(text(key), &n) ? n : int64_t{0};
    };
    RetainedPin pin;
    pin.identity = text("id");
    pin.url = text("url");
    if (pin.identity.empty() || pin.url.empty() || !seen.insert(pin.identity).second) continue;
    pin.space = text("space");
    pin.folder = text("folder");
    pin.title = text("title");
    pin.name = base::UTF8ToUTF16(text("name"));
    pin.emoji = base::UTF8ToUTF16(text("emoji"));
    pin.added_ms = number("added");
    pin.snooze_until_ms = number("snooze");
    pin.favorite = value->FindBool("favorite").value_or(false);
    out.push_back(std::move(pin));
  }
  return out;
}

// `now`: the kept pins as this run's windows have built them. `before`: the ones the Profile had when the browser last ran, less any removed since. Those of `before` that
// `now` lacks are put back beside their old neighbours (after the nearest earlier one that is in `now`, at the front when none is), so that their coming back is not a
// reordering either. One a window holds (`held`) is left out: what the window shows of it is newer than what was saved, and the reader of the list takes it from there.
inline std::vector<RetainedPin> WithCarriedPins(std::vector<RetainedPin> now, const std::vector<RetainedPin>& before, const std::set<std::string>& held) {
  if (before.empty()) return now;
  std::set<std::string> have;
  for (const RetainedPin& pin : now) have.insert(pin.identity);
  std::string anchor;  // "" is the front
  std::map<std::string, std::vector<const RetainedPin*>> missing;  // by the pin they follow
  size_t count = 0;
  for (const RetainedPin& pin : before) {
    if (have.contains(pin.identity)) {
      anchor = pin.identity;
    } else if (!held.contains(pin.identity)) {
      missing[anchor].push_back(&pin);
      ++count;
    }
  }
  if (count == 0) return now;
  std::vector<RetainedPin> out;
  out.reserve(now.size() + count);
  const auto put = [&out, &missing](const std::string& after) {
    if (const auto it = missing.find(after); it != missing.end()) {
      for (const RetainedPin* pin : it->second) out.push_back(*pin);
    }
  };
  put(std::string());
  for (RetainedPin& pin : now) {
    const std::string identity = pin.identity;
    out.push_back(std::move(pin));
    put(identity);
  }
  return out;
}

// What the windows of a Profile hold once they are all back: the identities of their tabs, and of their pins the (Space, saved address) by identity (a pin mirrored into several
// windows is one).
struct PinsHeld {
  std::set<std::string> identities;
  std::map<std::string, std::pair<std::string, std::string>> pins;
  // Those of `pins` that session restore brought back in this run: the folder each is in, and whether it is a Favorite.
  std::map<std::string, std::pair<std::string, bool>> restored;
};

// Whether that pass could still give a restored pin a saved identity: one of the restored is not in the list as it was saved (`before`), and one of the saved did not come
// back. Until the pass has run, the Hub would be told of both.
inline bool PutBackMayRename(const std::vector<RetainedPin>& before, const std::set<std::string>& restored) {
  const size_t came_back = static_cast<size_t>(std::ranges::count_if(before, [&](const RetainedPin& pin) { return restored.contains(pin.identity); }));
  return came_back < before.size() && came_back < restored.size();
}

// The saved pins to put back then (window_pins.cc: PutBackKeptPins): those of `before` (as the list was saved, less what was removed since) that no window holds. A pin that session
// restore brought back under an identity the list never had is, by its address in the same Space, one of the missing ones: it stands for that one and no other, and `stands` says
// which (its identity -> the saved pin's). That is the one in the same folder, a Favorite for a Favorite; failing that, only when one saved pin and one such copy are left at that
// place, since taking another's would leave its folder without it (and never for a copy removed here: the saved one would go on a guess). Every other held pin stands for itself only: two pins of one page, in two folders, are two pins, and so is one
// the person made of the same page since the start. `order` is the Profile's pins in their order; the result keeps it. Never one noted as removed
// (`removed`). A pin whose Space is not among `spaces` (the Profile's, the first first) takes the first: that Space was lost, since one that is deleted takes its pins off the list.
// One whose folder is not one of its Space (`folders`: folder -> Space) goes to the top of it.
inline std::vector<RetainedPin> KeptPinsToPutBack(const std::vector<RetainedPin>& order, const std::vector<RetainedPin>& before, const PinsHeld& held,
                                                  const std::set<std::string>& removed, const std::vector<std::string>& spaces,
                                                  const std::map<std::string, std::string>& folders, std::map<std::string, std::string>* stands = nullptr) {
  std::set<std::string> saved;
  for (const RetainedPin& pin : before) saved.insert(pin.identity);
  using Place = std::pair<std::string, std::string>;  // Space, saved address
  std::map<Place, std::vector<std::string>> copies;    // the restored pins under identities never saved, per place
  for (const auto& [identity, place] : held.pins)
    if (held.restored.contains(identity) && !saved.contains(identity)) copies[place].push_back(identity);
  std::vector<const RetainedPin*> missing;
  for (const RetainedPin& pin : order)
    if (saved.contains(pin.identity) && !removed.contains(pin.identity) && !held.identities.contains(pin.identity)) missing.push_back(&pin);
  std::set<std::string> stood;  // the missing pins a copy is
  const auto take = [&](const RetainedPin& pin, std::vector<std::string>& at, std::vector<std::string>::iterator copy) {
    stood.insert(pin.identity);
    if (stands) (*stands)[*copy] = pin.identity;
    at.erase(copy);
  };
  for (const RetainedPin* pin : missing) {
    std::vector<std::string>& at = copies[{pin->space, pin->url}];
    const auto copy = std::ranges::find_if(at, [&](const std::string& identity) { return held.restored.at(identity) == std::pair(pin->folder, pin->favorite); });
    if (copy != at.end()) take(*pin, at, copy);
  }
  std::map<Place, int> left;
  for (const RetainedPin* pin : missing)
    if (!stood.contains(pin->identity)) ++left[{pin->space, pin->url}];
  for (const RetainedPin* pin : missing) {
    std::vector<std::string>& at = copies[{pin->space, pin->url}];
    if (!stood.contains(pin->identity) && left[{pin->space, pin->url}] == 1 && at.size() == 1 && !removed.contains(at.front())) take(*pin, at, at.begin());
  }
  std::vector<RetainedPin> out;
  for (const RetainedPin* pin : missing) {
    if (stood.contains(pin->identity)) continue;
    RetainedPin back = *pin;
    if (std::find(spaces.begin(), spaces.end(), back.space) == spaces.end()) {
      if (spaces.empty()) continue;  // (nowhere to put it: it stays on the list)
      back.space = spaces.front();
    }
    if (const auto folder = folders.find(back.folder); folder == folders.end() || folder->second != back.space) back.folder.clear();
    out.push_back(std::move(back));
  }
  return out;
}

// One pass of putting saved pins back (window_pins.cc: PutBackKeptPins): what each normal window of the Profile is to get, in the order of `windows`. A saved pin no window holds
// is for every one of them, and `put_back` keeps its identity for the run: a window made later without it (the crash bubble's Restore makes such windows, and the session it
// restores never had the pin) gets it too. `elsewhere` are the identities of the tabs of the Profile's other windows (a popup, Little Crescent): held while they are open. What
// KeptPinsToPutBack leaves out, a removed pin first of all, is left out here too.
inline std::vector<std::vector<RetainedPin>> PinsToPutBack(const std::vector<RetainedPin>& order, const std::vector<RetainedPin>& before, const std::vector<PinsHeld>& windows,
                                                           const std::set<std::string>& elsewhere, const std::set<std::string>& removed, const std::vector<std::string>& spaces,
                                                           const std::map<std::string, std::string>& folders, std::set<std::string>* put_back,
                                                           std::map<std::string, std::string>* stands = nullptr) {
  PinsHeld all;
  all.identities = elsewhere;
  for (const PinsHeld& window : windows) {
    all.identities.insert(window.identities.begin(), window.identities.end());
    all.pins.insert(window.pins.begin(), window.pins.end());
    all.restored.insert(window.restored.begin(), window.restored.end());
  }
  std::map<std::string, std::string> matched;
  for (const RetainedPin& pin : KeptPinsToPutBack(order, before, all, removed, spaces, folders, &matched)) put_back->insert(pin.identity);
  if (stands) *stands = matched;
  std::vector<RetainedPin> recovered;
  for (const RetainedPin& pin : order)
    if (put_back->contains(pin.identity)) recovered.push_back(pin);
  std::vector<std::vector<RetainedPin>> out;
  for (PinsHeld window : windows) {
    window.identities.insert(elsewhere.begin(), elsewhere.end());
    // A copy that is a saved pin is that pin in its window too: matched once, for all of them.
    for (const auto& [copy, pin] : matched)
      if (window.restored.erase(copy) > 0) window.identities.insert(pin);
    out.push_back(KeptPinsToPutBack(order, recovered, window, removed, spaces, folders));
  }
  return out;
}

}  // namespace crescent
