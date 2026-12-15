// Copyright 2026 Crescent Authors. MIT License.
// Crescent notices: informational toasts (zoom level, press-again hint).
// Pure text and timing rules, checked by keyboard_policy_smoke.
#ifndef CRESCENT_NOTICE_POLICY_H_
#define CRESCENT_NOTICE_POLICY_H_

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>

#include "base/strings/string_number_conversions.h"
#include "base/time/time.h"

namespace crescent {

// Long enough to read, then gone: 1.5 s plus 60 ms per character, between
// 2.5 s and 6 s. Notices with a button keep Chromium's own timeout.
inline base::TimeDelta NoticeDuration(size_t characters) {
  return std::clamp(base::Milliseconds(1500) +
                        base::Milliseconds(60) * static_cast<int64_t>(characters),
                    base::Milliseconds(2500), base::Seconds(6));
}

inline std::u16string ZoomNoticeText(int percent) {
  return u"Zoom " + base::NumberToString16(percent) + u"%";
}

// "Press ⌘S again: Show / Hide Sidebar". The command label comes from the
// shortcut catalog, so it is a name rather than a verb phrase.
inline std::u16string PressAgainNoticeText(const std::u16string& keys,
                                           const std::u16string& command) {
  return command.empty() ? u"Press " + keys + u" again"
                         : u"Press " + keys + u" again: " + command;
}

}  // namespace crescent

#endif  // CRESCENT_NOTICE_POLICY_H_
