// Copyright 2026 Crescent Authors. MIT License.
// When a page counts as in use, for a request from another computer to archive it (crescent/archive_elsewhere.h, SPEC 6.14). Pure rules, checked by other_computers_smoke; what the browser
// sees is crescent/tab_use.h.
#ifndef CRESCENT_TAB_USE_POLICY_H_
#define CRESCENT_TAB_USE_POLICY_H_

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace crescent {

// Waking or unlocking the computer is not a use of the page that happens to be in front: what is touched in this time after it does not count (a press in the page itself does).
inline constexpr int64_t kWakeMs = 60 * 1000;

// When the pages in front were used, as told by the last touch of the keyboard or pointer: `touched`, or 0 when that touch says nothing. `usable`: the screen is on and unlocked, `since` when that
// began (0: before the browser started).
inline int64_t UseOfTouch(int64_t touched, bool usable, int64_t since) { return usable && (since == 0 || touched > since + kWakeMs) ? touched : 0; }

// `front`: the page is the one a window on the screen shows.
struct TabUseFacts {
  bool front = false, usable = true, full_screen = false;
  int64_t last_use = 0;
};
inline bool TabInUse(const TabUseFacts& facts, int64_t now, int64_t used_ms, int64_t front_ms) {
  if (!facts.front || !facts.usable) return facts.last_use > now - used_ms;
  return facts.full_screen || facts.last_use > now - front_ms;  // (a film, a presentation: nobody touches anything for hours)
}

// Whether the state of a page's forms, as it is kept with a tab's history (Blink's DocumentState::ToStateVector: a signature, then per form its key and how many controls, then per control its name, its
// type and its values), holds something a person typed. A control that was not changed has no value; a check box or a list always has one, and says nothing. A state that reads another way may
// hold anything: true.
inline bool FormStateHasText(const std::vector<std::optional<std::u16string>>& state) {
  if (state.empty()) return false;
  size_t at = 1;
  const auto number = [&](size_t* out) {
    if (at >= state.size() || !state[at] || state[at]->empty() || state[at]->size() > 6) return false;
    *out = 0;
    for (const char16_t c : *state[at]) {
      if (c < u'0' || c > u'9') return false;
      *out = *out * 10 + (c - u'0');
    }
    ++at;
    return true;
  };
  while (at < state.size()) {
    ++at;  // the form's key
    size_t controls = 0;
    if (!number(&controls)) return true;
    for (; controls > 0; --controls) {
      if (at + 2 >= state.size()) return true;
      const std::u16string type = state[at + 1].value_or(std::u16string());
      at += 2;
      size_t values = 0;
      if (!number(&values) || at + values > state.size()) return true;
      bool text = false;
      for (; values > 0; --values, ++at) text = text || !state[at].value_or(std::u16string()).empty();
      if (text && type != u"hidden" && type != u"checkbox" && type != u"radio" && type != u"select-one" && type != u"select-multiple") return true;
    }
  }
  return false;
}

// Whether a Profile that has a window here is the one a tab is in. One with no id yet (`sync_id` "") is not known to be: a tab that is not in it is not a tab that was closed.
inline bool IsHomeProfile(std::string_view sync_id, bool shared, std::string_view wanted) { return shared && !sync_id.empty() && sync_id == wanted; }

// How long to wait after a write that failed (a full disk) before the next one: a minute, doubling, at most an hour.
inline int64_t NextRetryMs(int64_t last) { return std::clamp<int64_t>(last * 2, 60 * 1000, 60 * 60 * 1000); }

}  // namespace crescent

#endif  // CRESCENT_TAB_USE_POLICY_H_
