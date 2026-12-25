// Copyright 2026 Crescent Authors. MIT License.
// The pins a Profile keeps, across restarts (crescent/window_pins.h: RetainedProfilePins).
//
// The kept pins are what the Profile has pinned, whatever its windows show; a pin leaves them only when the person, or a command made for them, removes it. Held in memory
// alone that lasted until the browser quit: the next start rebuilt the list from the windows session restore brought back, so a restore that brought back only some of them
// (a damaged or cut-short session, the window with the pins closed before quitting) read as the person having unpinned the rest, and sync trashed them on every device.
// Fewer than the mass-removal threshold went without a question. So the list is also written to the Profile's preferences, and a pin that was in it at the start and is in
// no window stays the Profile's until it is removed here.
#pragma once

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
    text("own_space", pin.own_space);
    text("own_folder", pin.own_folder);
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
    pin.own_space = text("own_space");
    pin.own_folder = text("own_folder");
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

// The kept pins to make again in the Profile's windows once a start has settled: those of `before` that are no tab of any window (`tabs`), so that the person sees what sync is told the
// Profile has. A Space or folder that is gone by now was not deleted with its pins (that takes them off the list): the pin goes to the first Space, or out of the folder. `spaces` are the
// Profile's Spaces in order, `folder_space` says which Space each folder is in. With no Space there is no place for any, and they stay on the list.
inline std::vector<RetainedPin> PinsToBringBack(const std::vector<RetainedPin>& before, const std::set<std::string>& tabs, const std::vector<std::string>& spaces,
                                                const std::map<std::string, std::string>& folder_space) {
  std::vector<RetainedPin> out;
  if (spaces.empty()) return out;
  const std::set<std::string> real(spaces.begin(), spaces.end());
  for (const RetainedPin& kept : before) {
    if (tabs.contains(kept.identity)) continue;
    RetainedPin pin = kept;
    if (!real.contains(pin.space)) pin.space = spaces.front();
    const auto folder = folder_space.find(pin.folder);
    if (pin.favorite || folder == folder_space.end() || folder->second != pin.space) pin.folder.clear();
    out.push_back(std::move(pin));
  }
  return out;
}

}  // namespace crescent
