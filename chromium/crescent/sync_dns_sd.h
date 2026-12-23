// Copyright 2026 Crescent Authors. MIT License.
// What the Hub's DNS-SD registration is made of on Windows (sync_bonjour_win.cc), where the system takes whole names and lists where macOS's dns_sd takes parts.
// Pure, so that it can be checked without a network (sync_dns_sd_smoke).
#ifndef CRESCENT_SYNC_DNS_SD_H_
#define CRESCENT_SYNC_DNS_SD_H_

#include <stddef.h>
#include <stdint.h>

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace crescent {

// The service the Mac advertises and both look for (SPEC 10.4), as a whole name in `local.`.
inline constexpr std::string_view kDnsSdHubService = "_crescent-hub._tcp.local";

// The bytes of `text` that fit in `bytes`, cut between characters of its UTF-8.
inline std::string DnsSdCut(std::string_view text, size_t bytes) {
  if (text.size() <= bytes) return std::string(text);
  size_t end = bytes;
  while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) --end;
  return std::string(text.substr(0, end));
}

// What tells two Hubs of one computer apart: the last six letters and digits of the Hub's own device id (the TXT record's `h`).
inline std::string DnsSdTag(std::string_view hub_device) {
  std::string tag;
  for (auto it = hub_device.rbegin(); it != hub_device.rend() && tag.size() < 6; ++it) {
    if ((*it >= 'a' && *it <= 'z') || (*it >= 'A' && *it <= 'Z') || (*it >= '0' && *it <= '9')) tag.insert(tag.begin(), *it);
  }
  return tag;
}

// The service name of a Hub on a computer called `computer`: "<base> (<computer> <tag>)", at most a DNS label's 63 bytes. macOS's responder numbers a second Hub of the
// same name by itself; here the computer's name keeps two computers apart and the tag two installations on one. A dot or a backslash would split or escape the label, so
// neither is kept. It is the same at every start of the same Hub; no client reads it (a phone knows its Hub by the TXT record).
inline std::string DnsSdName(std::string_view base, std::string_view computer, std::string_view tag = {}) {
  std::string clean;
  for (const char c : computer) {
    if (static_cast<unsigned char>(c) >= 0x20 && c != 0x7F && c != '.' && c != '\\') clean.push_back(c);
  }
  const size_t fixed = base.size() + 3 + (tag.empty() ? 0 : tag.size() + 1);  // " (", ")" and " <tag>"
  if (fixed >= 63) return DnsSdCut(base, 63);
  std::string inside = DnsSdCut(clean, 63 - fixed);
  if (!tag.empty()) inside += (inside.empty() ? "" : " ") + std::string(tag);
  return inside.empty() ? DnsSdCut(base, 63) : std::string(base) + " (" + inside + ")";
}

struct DnsSdService {
  std::string instance;  // "<name>._crescent-hub._tcp.local"
  std::string host;      // "<computer>.local": the name Windows itself answers for
  uint16_t port = 0;
  std::vector<std::pair<std::string, std::string>> txt;
};

// nullopt for what macOS's registration refuses too (sync_bonjour.cc): an empty name or one over 63 bytes, a port outside 1-65535, a TXT entry with an empty key or
// longer than 255 bytes; and for a computer with no host name.
inline std::optional<DnsSdService> MakeDnsSdService(std::string_view name, std::string_view host_name, int port,
                                                     const std::vector<std::pair<std::string, std::string>>& txt) {
  if (name.empty() || name.size() > 63 || host_name.empty() || port < 1 || port > 65535) return std::nullopt;
  for (const auto& [key, value] : txt) {
    if (key.empty() || value.size() > 255 || key.size() + value.size() + 1 > 255) return std::nullopt;
  }
  DnsSdService service;
  service.instance = std::string(name) + "." + std::string(kDnsSdHubService);
  service.host = std::string(host_name) + ".local";
  service.port = static_cast<uint16_t>(port);
  service.txt = txt;
  return service;
}

// The service name in a whole instance name of this service, with DNS escapes ("\." and "\032") undone; "" when `full` is not one.
inline std::string DnsSdInstanceLabel(std::string_view full) {
  if (!full.empty() && full.back() == '.') full.remove_suffix(1);
  if (full.size() <= kDnsSdHubService.size() + 1) return std::string();
  const size_t dot = full.size() - kDnsSdHubService.size() - 1;
  if (full[dot] != '.') return std::string();
  for (size_t i = 0; i < kDnsSdHubService.size(); ++i) {
    const char c = full[dot + 1 + i];
    if ((c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c) != kDnsSdHubService[i]) return std::string();
  }
  const std::string_view label = full.substr(0, dot);
  std::string out;
  for (size_t i = 0; i < label.size(); ++i) {
    if (label[i] != '\\' || i + 1 >= label.size()) {
      out.push_back(label[i]);
      continue;
    }
    auto digit = [&](size_t at) { return at < label.size() && label[at] >= '0' && label[at] <= '9'; };
    if (digit(i + 1) && digit(i + 2) && digit(i + 3)) {
      const int value = (label[i + 1] - '0') * 100 + (label[i + 2] - '0') * 10 + (label[i + 3] - '0');
      out.push_back(static_cast<char>(value));
      i += 3;
    } else {
      out.push_back(label[++i]);
    }
  }
  return out;
}

}  // namespace crescent

#endif  // CRESCENT_SYNC_DNS_SD_H_
