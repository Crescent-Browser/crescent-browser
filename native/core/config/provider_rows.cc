// Copyright 2026 Crescent Authors. MIT License.
// What a provider prints: see provider_rows.h.
#include "native/core/config/provider_rows.h"

#include <algorithm>
#include <array>
#include <cstdint>

namespace crescent::config {

namespace {

bool OnlySpaces(std::string_view text) { return text.find_first_not_of(' ') == std::string_view::npos; }

// The code point that starts at text[pos]; false when the bytes there are not a well-formed UTF-8 character (a stray continuation byte, an overlong form, a surrogate,
// a value past U+10FFFF, or a character cut short).
bool DecodeAt(std::string_view text, size_t pos, uint32_t* cp, size_t* length) {
  const auto at = [&](size_t i) { return static_cast<unsigned char>(text[i]); };
  const unsigned char lead = at(pos);
  size_t n = 0;
  uint32_t value = 0;
  uint32_t least = 0;
  if (lead < 0x80) {
    *cp = lead;
    *length = 1;
    return true;
  } else if ((lead & 0xE0) == 0xC0) {
    n = 2;
    value = lead & 0x1F;
    least = 0x80;
  } else if ((lead & 0xF0) == 0xE0) {
    n = 3;
    value = lead & 0x0F;
    least = 0x800;
  } else if ((lead & 0xF8) == 0xF0) {
    n = 4;
    value = lead & 0x07;
    least = 0x10000;
  } else {
    return false;
  }
  if (pos + n > text.size()) return false;
  for (size_t i = 1; i < n; ++i) {
    if ((at(pos + i) & 0xC0) != 0x80) return false;
    value = (value << 6) | (at(pos + i) & 0x3F);
  }
  if (value < least || value > 0x10FFFF || (value >= 0xD800 && value <= 0xDFFF)) return false;
  *cp = value;
  *length = n;
  return true;
}

bool IsForbiddenRowCodePoint(uint32_t cp) {
  if (cp < 0x20 || (cp >= 0x7F && cp <= 0x9F)) return true;  // C0, DEL, C1
  if (cp == 0x061C) return true;
  if (cp >= 0x200B && cp <= 0x200F) return true;
  if (cp == 0x2028 || cp == 0x2029) return true;
  if (cp >= 0x202A && cp <= 0x202E) return true;
  if (cp >= 0x2060 && cp <= 0x2064) return true;
  if (cp >= 0x2066 && cp <= 0x206F) return true;
  return cp == 0xFEFF;
}

bool EqualsIgnoreCaseAscii(std::string_view text, std::string_view lower) {
  if (text.size() != lower.size()) return false;
  for (size_t i = 0; i < text.size(); ++i) {
    char c = text[i];
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    if (c != lower[i]) return false;
  }
  return true;
}

// One line, without its line end: true and the row, or false when the line is dropped. Nothing is trimmed: a field is what the program printed.
bool ReadLine(std::string_view line, const ProviderRowLimits& limits, ProviderRow* row) {
  // The fields. A line with no TAB is a label that is also the value; more than two TABs is one field too many.
  std::array<std::string_view, 3> fields;
  size_t count = 0;
  size_t start = 0;
  for (;;) {
    if (count == fields.size()) return false;
    const size_t tab = line.find('\t', start);
    if (tab == std::string_view::npos) {
      fields[count++] = line.substr(start);
      break;
    }
    fields[count++] = line.substr(start, tab - start);
    start = tab + 1;
  }
  const std::string_view label = fields[0];
  const std::string_view value = count >= 2 ? fields[1] : label;
  const std::string_view subtitle = count >= 3 ? fields[2] : std::string_view();
  if (OnlySpaces(label) || OnlySpaces(value)) return false;
  if (label.size() > limits.max_label_bytes || subtitle.size() > limits.max_subtitle_bytes || value.size() > limits.max_value_bytes) return false;
  // The text a person reads is held to one rule for what cannot be seen or changes how text runs, and bytes that are not UTF-8 break it. The value is not shown, but it
  // goes into an address or a program's argument, so it is held to the same rule.
  if (HasForbiddenRowCharacter(label) || HasForbiddenRowCharacter(value) || HasForbiddenRowCharacter(subtitle)) return false;
  if (limits.value_is_address && !IsPlainWebAddress(value, limits.max_value_bytes)) return false;
  row->label = std::string(label);
  row->value = std::string(value);
  row->subtitle = std::string(subtitle);
  return true;
}

}  // namespace

ProviderRowLimits ProviderRowLimitsFor(const CommandEntry& entry) {
  ProviderRowLimits limits;
  if (entry.kind != CommandKind::kProvider) return limits;
  limits.max_rows = std::min(limits.max_rows, static_cast<size_t>(std::max(entry.provider.max_rows, 0)));
  limits.value_is_address = entry.provider.action == ProviderAction::kOpenAddress;
  return limits;
}

bool HasForbiddenRowCharacter(std::string_view text) {
  for (size_t pos = 0; pos < text.size();) {
    uint32_t cp = 0;
    size_t length = 1;
    if (!DecodeAt(text, pos, &cp, &length) || IsForbiddenRowCodePoint(cp)) return true;
    pos += length;
  }
  return false;
}

bool IsPlainWebAddress(std::string_view text, size_t max_bytes) {
  if (text.empty() || text.size() > max_bytes) return false;
  for (const char c : text) {
    if (static_cast<unsigned char>(c) <= 0x20 || static_cast<unsigned char>(c) == 0x7F) return false;
  }
  if (HasForbiddenRowCharacter(text)) return false;
  size_t scheme = 0;
  if (text.size() >= 8 && EqualsIgnoreCaseAscii(text.substr(0, 8), "https://")) scheme = 8;
  else if (text.size() >= 7 && EqualsIgnoreCaseAscii(text.substr(0, 7), "http://")) scheme = 7;
  if (scheme == 0) return false;
  const std::string_view rest = text.substr(scheme);
  // The authority is what is before the first / ? or #. It is a site and an optional port, and never a user name or password.
  const std::string_view authority = rest.substr(0, rest.find_first_of("/?#"));
  if (authority.empty() || authority.find('@') != std::string_view::npos) return false;
  std::string_view host;
  std::string_view after;  // what follows the site: nothing, or :port
  if (authority.front() == '[') {
    // An IPv6 address in brackets: hex digits, colons and dots, with at least one colon.
    const size_t close = authority.find(']');
    if (close == std::string_view::npos) return false;
    host = authority.substr(1, close - 1);
    after = authority.substr(close + 1);
    if (host.find(':') == std::string_view::npos) return false;
    for (const char c : host) {
      const bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
      if (!hex && c != ':' && c != '.') return false;
    }
  } else {
    const size_t colon = authority.find(':');
    host = authority.substr(0, colon);
    after = colon == std::string_view::npos ? std::string_view() : authority.substr(colon);
    if (host.find_first_of("[]") != std::string_view::npos) return false;
  }
  if (host.empty()) return false;
  if (after.empty()) return true;
  if (after.front() != ':') return false;
  // :port is digits whose number is at most 65535; leading zeros are part of the same number (:000443 is :443).
  uint32_t port = 0;
  for (const char c : after.substr(1)) {
    if (c < '0' || c > '9') return false;
    port = port * 10 + static_cast<uint32_t>(c - '0');
    if (port > 65535) return false;
  }
  return true;
}

ProviderRows ParseProviderRows(std::string_view output, const ProviderRowLimits& limits) {
  ProviderRows result;
  if (output.size() > limits.max_bytes) {
    result.over_limit = true;  // the run failed: nothing in it is a row
    return result;
  }
  size_t pos = 0;
  while (pos < output.size()) {
    size_t end = output.find('\n', pos);
    if (end == std::string_view::npos) end = output.size();
    std::string_view line = output.substr(pos, end - pos);
    const bool has_lf = end < output.size();
    pos = end + 1;
    // A CR belongs to the line end only in CRLF. Any other CR stays in the line, which is then dropped (a CR is a control character), and so does one at the very end
    // with no LF after it.
    if (has_lf && !line.empty() && line.back() == '\r') line.remove_suffix(1);
    if (line.empty()) continue;
    if (result.rows.size() >= limits.max_rows) {
      ++result.ignored;
      continue;
    }
    ProviderRow row;
    if (ReadLine(line, limits, &row)) result.rows.push_back(std::move(row));
    else ++result.dropped;
  }
  return result;
}

}  // namespace crescent::config
