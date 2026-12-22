// Copyright 2026 Crescent Authors. MIT License.
// Which addresses a script or a mod may open or pin: http and https only, written in full. One rule, used by the control channel's `tabs open` and `pins add`
// (native/core/control/actions.h) and by chrome.crescent's `tabs.open` and `pins.add` (chromium/crescent/mod_api_methods.cc). Here and not in the control channel's core
// because mods' code is also built where there is no channel.
//
// Pure, C++20, standard library only.
#pragma once

#include <cstddef>
#include <string_view>

namespace crescent::config {

// Whether `url` is http or https, written in full, with a host, and with no space or control character. So never javascript:, file:, data:, chrome:, an extension page,
// view-source:, blob: or about:.
inline bool IsOpenableAddress(std::string_view url) {
  for (const char c : url) {
    const auto byte = static_cast<unsigned char>(c);
    if (byte <= 0x20 || byte == 0x7f) return false;
  }
  const auto starts = [url](std::string_view head) {
    if (url.size() < head.size()) return false;
    for (size_t i = 0; i < head.size(); ++i) {
      const char c = url[i];
      if ((c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c) != head[i]) return false;
    }
    return true;
  };
  size_t host_at = 0;
  if (starts("http://")) {
    host_at = 7;
  } else if (starts("https://")) {
    host_at = 8;
  } else {
    return false;
  }
  const std::string_view rest = url.substr(host_at);
  const std::string_view authority = rest.substr(0, rest.find_first_of("/?#\\"));
  const std::string_view host = authority.substr(authority.rfind('@') + 1);  // all of it when there is no '@'
  return !host.empty() && host.front() != ':';
}

// The longest address a pin keeps across a restart, in bytes of the address as the browser writes it out. The session writer gives one saved tab field 65535 -
// 1024 bytes, its key counted in, and writes an empty string for more (components/sessions/core/base_session_service_commands.cc,
// CreateAddExtraDataCommand: the largest SessionCommand::size_type less 1024, and WriteStringToPickle takes less than that). A pin's saved address is under the
// key "crescent.saved_url.v1", 21 bytes.
inline constexpr size_t kMaxPinAddressBytes = 65535 - 1024 - 21 - 1;

}  // namespace crescent::config
