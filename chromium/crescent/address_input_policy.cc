// Copyright 2026 Crescent Authors. MIT License.
#include "address_input_policy.h"

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#endif

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

#if defined(__APPLE__) && TARGET_OS_IPHONE
#include <CoreFoundation/CoreFoundation.h>
#else
#include <unicode/ubrk.h>
#include <unicode/unorm2.h>
#include <unicode/ustring.h>
#endif

#include <unicode/uchar.h>
#include <unicode/uidna.h>
#include <unicode/utf8.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <memory>
#include <vector>

namespace crescent {
namespace {

constexpr size_t kMaxInput = 8192;
constexpr std::string_view kPairMarker = "crescent-pair://";
constexpr std::string_view kLocalURLs[] = {"about:blank", "chrome://settings/"};
constexpr std::string_view kLocalNames[] = {
    "localhost", "local", "internal", "lan", "home", "home.arpa"};

bool IsAlpha(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

bool IsDigit(char c) {
  return c >= '0' && c <= '9';
}

int Hex(char c) {
  const auto index = std::string_view("0123456789abcdef").find(c >= 'A' && c <= 'F' ? c + 32 : c);
  return index == std::string_view::npos ? -1 : static_cast<int>(index);
}

bool IsDecimal(std::string_view s) {
  return !s.empty() && std::ranges::all_of(s, IsDigit);
}

std::string LowerASCII(std::string_view s) {
  std::string result(s);
  for (char& c : result) {
    if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
  }
  return result;
}

std::string_view Trim(std::string_view s) {
  int32_t start = 0;
  int32_t end = static_cast<int32_t>(s.size());
  while (start < end) {
    int32_t next = start;
    UChar32 c;
    U8_NEXT(s.data(), next, end, c);
    if (!u_isUWhiteSpace(c)) break;
    start = next;
  }
  while (start < end) {
    int32_t previous = end;
    UChar32 c;
    U8_PREV(s.data(), start, previous, c);
    if (!u_isUWhiteSpace(c)) break;
    end = previous;
  }
  return s.substr(start, end - start);
}

bool HasControl(std::string_view s) {
  for (int32_t i = 0; i < static_cast<int32_t>(s.size());) {
    UChar32 c;
    U8_NEXT(s.data(), i, s.size(), c);
    if (c < 0 || u_iscntrl(c) || u_hasBinaryProperty(c, UCHAR_BIDI_CONTROL)) {
      // Joiners are ordinary text (including emoji). IDNA separately checks their context.
      if (c != 0x200C && c != 0x200D) return true;
    }
  }
  return false;
}

bool HasWhitespace(std::string_view s) {
  for (int32_t i = 0; i < static_cast<int32_t>(s.size());) {
    UChar32 c;
    U8_NEXT(s.data(), i, s.size(), c);
    if (u_isUWhiteSpace(c)) return true;
  }
  return false;
}

std::string DecodePercent(std::string_view s) {
  std::string decoded;
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '%' && i + 2 < s.size() && Hex(s[i + 1]) >= 0 && Hex(s[i + 2]) >= 0) {
      decoded.push_back(static_cast<char>(Hex(s[i + 1]) * 16 + Hex(s[i + 2])));
      i += 2;
    } else {
      decoded.push_back(s[i]);
    }
  }
  return decoded;
}

std::vector<std::string_view> Labels(std::string_view host) {
  std::vector<std::string_view> labels;
  for (;;) {
    const size_t dot = host.find('.');
    labels.push_back(host.substr(0, dot));
    if (dot == std::string_view::npos) return labels;
    host.remove_prefix(dot + 1);
  }
}

bool IsNumericLabel(std::string_view label) {
  return IsDecimal(label) ||
         (label.size() > 2 && LowerASCII(label.substr(0, 2)) == "0x" &&
          std::ranges::all_of(label.substr(2), [](char c) { return Hex(c) >= 0; }));
}

bool IsIPv4(const std::vector<std::string_view>& labels) {
  return labels.size() == 4 && std::ranges::all_of(labels, [](std::string_view label) {
    if (!IsDecimal(label) || label.size() > 3 || (label.size() > 1 && label[0] == '0')) return false;
    int octet = 0;
    std::from_chars(label.data(), label.data() + label.size(), octet);
    return octet <= 255;
  });
}

std::optional<std::string> IPv6(std::string_view raw) {
  const std::string input(raw);
  in6_addr ip{};
  char output[INET6_ADDRSTRLEN]{};
#if defined(_WIN32)
  if (InetPtonA(AF_INET6, input.c_str(), &ip) != 1 ||
      !InetNtopA(AF_INET6, &ip, output, sizeof(output))) return std::nullopt;
#else
  if (inet_pton(AF_INET6, input.c_str(), &ip) != 1 ||
      !inet_ntop(AF_INET6, &ip, output, sizeof(output))) return std::nullopt;
#endif
  return "[" + LowerASCII(output) + "]";
}

std::optional<std::string> DNSName(std::string_view host) {
  UErrorCode error = U_ZERO_ERROR;
  std::unique_ptr<UIDNA, decltype(&uidna_close)> idna(
      uidna_openUTS46(UIDNA_USE_STD3_RULES | UIDNA_CHECK_BIDI | UIDNA_CHECK_CONTEXTJ |
                         UIDNA_NONTRANSITIONAL_TO_ASCII,
                     &error),
      &uidna_close);
  if (U_FAILURE(error)) return std::nullopt;
  std::array<char, 255> output{};
  UIDNAInfo info = UIDNA_INFO_INITIALIZER;
  const int length = uidna_nameToASCII_UTF8(idna.get(), host.data(), static_cast<int32_t>(host.size()),
                                           output.data(), output.size(), &info, &error);
  if (U_FAILURE(error) || info.errors || length <= 0 || length >= static_cast<int>(output.size()))
    return std::nullopt;
  std::string result = LowerASCII(std::string_view(output.data(), length));
  if (result.ends_with('.')) result.pop_back();
  if (result.empty() || result.size() > 253) return std::nullopt;
  return result;
}

bool IsLocalName(std::string_view host) {
  return std::ranges::any_of(kLocalNames, [host](std::string_view name) {
    return host == name || (host.ends_with(name) && host[host.size() - name.size() - 1] == '.');
  });
}

// This representation is only for the safety checks. Navigation and exact
// search keep the original spelling and delimiters.
std::optional<std::string> NormalizeForInspection(std::string_view input) {
  std::string utf8;
#if defined(__APPLE__) && TARGET_OS_IPHONE
  using CFStringOwner = std::unique_ptr<const __CFString, decltype(&CFRelease)>;
  CFStringOwner original(CFStringCreateWithBytes(kCFAllocatorDefault,
      reinterpret_cast<const UInt8*>(input.data()), input.size(), kCFStringEncodingUTF8, false), &CFRelease);
  if (!original) return std::nullopt;
  CFStringOwner normalized(CFStringCreateMutableCopy(kCFAllocatorDefault, 0, original.get()), &CFRelease);
  if (!normalized) return std::nullopt;
  auto mutable_string = const_cast<CFMutableStringRef>(normalized.get());
  CFStringNormalize(mutable_string, kCFStringNormalizationFormKC);
  const CFIndex units = CFStringGetLength(normalized.get());
  utf8.resize(CFStringGetMaximumSizeForEncoding(units, kCFStringEncodingUTF8));
  CFIndex bytes = 0;
  if (CFStringGetBytes(normalized.get(), CFRangeMake(0, units), kCFStringEncodingUTF8,
                       0, false, reinterpret_cast<UInt8*>(utf8.data()), utf8.size(), &bytes) != units)
    return std::nullopt;
  utf8.resize(bytes);
#else
  UErrorCode error = U_ZERO_ERROR;
  const auto* nfkc = unorm2_getNFKCInstance(&error);
  if (U_FAILURE(error)) return std::nullopt;
  std::vector<UChar> original(input.size() + 1);
  int32_t original_size = 0;
  u_strFromUTF8(original.data(), original.size(), &original_size, input.data(), input.size(), &error);
  if (U_FAILURE(error)) return std::nullopt;
  const int32_t capacity = unorm2_normalize(nfkc, original.data(), original_size, nullptr, 0, &error);
  if (error != U_BUFFER_OVERFLOW_ERROR && U_FAILURE(error)) return std::nullopt;
  error = U_ZERO_ERROR;
  std::vector<UChar> normalized(capacity + 1);
  const int32_t size = unorm2_normalize(nfkc, original.data(), original_size, normalized.data(),
                                        normalized.size(), &error);
  if (U_FAILURE(error)) return std::nullopt;
  utf8.resize(static_cast<size_t>(size) * 3);
  int32_t bytes = 0;
  u_strToUTF8(utf8.data(), utf8.size(), &bytes, normalized.data(), size, &error);
  if (U_FAILURE(error)) return std::nullopt;
  utf8.resize(bytes);
#endif
  std::string result;
  for (int32_t i = 0; i < static_cast<int32_t>(utf8.size());) {
    const size_t start = i;
    UChar32 c;
    U8_NEXT(utf8.data(), i, utf8.size(), c);
    if (c < 0) return std::nullopt;
    if (u_charType(c) == U_FORMAT_CHAR) continue;
    // IDNA also treats the ideographic full stop as a DNS label separator.
    if (c == 0x3002) result.push_back('.');
    else result.append(utf8, start, i - start);
  }
  return result;
}

// Parentheses and other URI sub-delimiters can occur inside credentials.
bool HasUserinfoText(std::string_view text) {
  size_t start = 0;
  size_t colon = std::string_view::npos;
  for (int32_t i = 0; i < static_cast<int32_t>(text.size());) {
    const size_t offset = i;
    UChar32 c;
    U8_NEXT(text.data(), i, text.size(), c);
    if (u_isUWhiteSpace(c) ||
        (c < 128 && std::string_view("/\\?#<>").find(c) != std::string_view::npos)) {
      start = i;
      colon = std::string_view::npos;
    } else if (c == ':' && offset > start) {
      colon = offset;
    } else if (c == '@' && colon != std::string_view::npos) {
      return true;
    }
  }
  return false;
}

bool ContainsHTTPUserinfo(std::string_view text) {
  const auto lower = LowerASCII(text);
  for (size_t pos = 0; (pos = lower.find("://", pos)) != std::string::npos; ++pos) {
    const auto scheme = std::string_view(lower).substr(0, pos);
    if (!scheme.ends_with("http") && !scheme.ends_with("https")) continue;
    const size_t authority = pos + 3;
    for (int32_t i = static_cast<int32_t>(authority); i < static_cast<int32_t>(text.size());) {
      UChar32 c;
      U8_NEXT(text.data(), i, text.size(), c);
      if (c < 0 || u_isUWhiteSpace(c) ||
          (c < 128 && std::string_view("/\\?#<>").find(c) != std::string_view::npos)) break;
      if (c == '@' && static_cast<size_t>(i) > authority + 1) return true;
    }
  }
  return false;
}

bool Sensitive(std::string_view s) {
  // URL syntax anywhere in the inspected copy can expose paths, ports, or
  // userinfo. A whitespace-delimited host also needs the local/IP checks below.
  if (HasControl(s) || s.find_first_of(":/?#@\\[]") != std::string_view::npos) return true;
  auto unsafe_host = [s](std::string_view token) {
    const bool whole_input = token == s;
    while (token.starts_with('.')) token.remove_prefix(1);
    if (token.empty()) return false;
    if (auto host = DNSName(token)) {
      const auto labels = Labels(*host);
      const bool numeric = std::ranges::all_of(labels, IsNumericLabel);
      return IsLocalName(*host) || (numeric && (labels.size() > 1 || whole_input ||
                                              !IsDecimal(token) || token.size() >= 7));
    }
    return token.find('.') != std::string_view::npos;
  };
  size_t start = 0;
  for (int32_t i = 0; i < static_cast<int32_t>(s.size());) {
    const size_t offset = i;
    UChar32 c;
    U8_NEXT(s.data(), i, s.size(), c);
    if (u_isalnum(c) || c == '.' || c == '-' || c == '_') continue;
    if (unsafe_host(s.substr(start, offset - start))) return true;
    start = i;
  }
  return unsafe_host(s.substr(start));
}

bool LookupLength(std::string_view s) {
#if defined(__APPLE__) && TARGET_OS_IPHONE
  CFStringRef text = CFStringCreateWithBytes(kCFAllocatorDefault,
      reinterpret_cast<const UInt8*>(s.data()), s.size(), kCFStringEncodingUTF8, false);
  if (!text) return false;
  const CFIndex length = CFStringGetLength(text);
  CFIndex i = 0;
  int count = 0;
  while (i < length && count <= 128) {
    const CFRange range = CFStringGetRangeOfComposedCharactersAtIndex(text, i);
    i = range.location + range.length;
    ++count;
  }
  CFRelease(text);
  return count >= 2 && count <= 128;
#else
  UErrorCode error = U_ZERO_ERROR;
  UText text = UTEXT_INITIALIZER;
  utext_openUTF8(&text, s.data(), s.size(), &error);
  std::unique_ptr<UBreakIterator, decltype(&ubrk_close)> boundaries(
      ubrk_open(UBRK_CHARACTER, "root", nullptr, 0, &error), &ubrk_close);
  if (U_SUCCESS(error)) ubrk_setUText(boundaries.get(), &text, &error);
  int count = 0;
  if (U_SUCCESS(error)) {
    for (ubrk_first(boundaries.get()); count <= 128 && ubrk_next(boundaries.get()) != UBRK_DONE;)
      ++count;
  }
  boundaries.reset();
  utext_close(&text);
  return count >= 2 && count <= 128;
#endif
}

std::optional<std::string> EncodeComponent(std::string_view input, std::string_view delimiters) {
  std::string encoded;
  constexpr char kHex[] = "0123456789ABCDEF";
  for (size_t i = 0; i < input.size(); ++i) {
    const unsigned char c = input[i];
    if (c == '%') {
      if (i + 2 >= input.size() || Hex(input[i + 1]) < 0 || Hex(input[i + 2]) < 0)
        return std::nullopt;
      encoded.append(input.substr(i, 3));
      i += 2;
    } else if (IsAlpha(c) || IsDigit(c) || std::string_view("-._~!$&'()*+,;=").find(c) != std::string_view::npos ||
               delimiters.find(c) != std::string_view::npos) {
      encoded.push_back(c);
    } else {
      encoded.push_back('%');
      encoded.push_back(kHex[c >> 4]);
      encoded.push_back(kHex[c & 15]);
    }
  }
  return encoded;
}

struct Authority {
  std::string host;
  std::string userinfo;
  unsigned port = 0;
};

std::optional<Authority> ParseAuthority(std::string_view raw, bool explicit_http) {
  Authority result;
  const size_t at = raw.find('@');
  if (at != std::string_view::npos) {
    if (!explicit_http || at == 0 || raw.find('@', at + 1) != std::string_view::npos)
      return std::nullopt;
    auto userinfo = EncodeComponent(raw.substr(0, at), ":");
    if (!userinfo) return std::nullopt;
    result.userinfo = std::move(*userinfo);
    raw.remove_prefix(at + 1);
  }

  std::string_view port;
  if (raw.starts_with('[')) {
    const size_t end = raw.find(']');
    if (end == std::string_view::npos) return std::nullopt;
    auto ipv6 = IPv6(raw.substr(1, end - 1));
    if (!ipv6) return std::nullopt;
    result.host = std::move(*ipv6);
    port = raw.substr(end + 1);
  } else {
    const size_t colon = raw.find(':');
    auto host = DNSName(raw.substr(0, colon));
    if (!host) return std::nullopt;
    if (colon != std::string_view::npos) port = raw.substr(colon);
    const auto labels = Labels(*host);
    if (IsNumericLabel(labels.back())) {
      if (!IsIPv4(labels)) return std::nullopt;
    } else if (labels.size() == 1) {
      if (!explicit_http && port.empty() && *host != "localhost") return std::nullopt;
    } else if (labels.back().size() < 2 || !std::ranges::any_of(labels.back(), IsAlpha)) {
      return std::nullopt;
    }
    result.host = std::move(*host);
  }

  if (!port.empty()) {
    if (!port.starts_with(':')) return std::nullopt;
    port.remove_prefix(1);
    if (!IsDecimal(port) || std::from_chars(port.data(), port.data() + port.size(), result.port).ec != std::errc{} ||
        result.port == 0 || result.port > 65535) return std::nullopt;
  }
  return result;
}

bool IsScheme(std::string_view prefix) {
  return !prefix.empty() && IsAlpha(prefix[0]) &&
         std::ranges::all_of(prefix, [](char c) {
           return IsAlpha(c) || IsDigit(c) || c == '+' || c == '-' || c == '.';
         });
}

}  // namespace

bool IsSafeSearchText(std::string_view utf8) {
  if (utf8.empty() || utf8.size() > kMaxInput) return false;
  if (HasControl(utf8)) return false;
  const auto normalized = NormalizeForInspection(utf8);
  if (!normalized || Sensitive(*normalized)) return false;
  const auto decoded = NormalizeForInspection(DecodePercent(*normalized));
  return decoded && !Sensitive(*decoded);
}

AddressDecision ClassifyAddressInput(std::string_view utf8) {
  const AddressDecision blocked{AddressKind::kBlocked, {}, {}};
  if (utf8.size() > kMaxInput) return blocked;
  const auto input = Trim(utf8);
  if (input.empty()) return {AddressKind::kEmpty, {}, {}};
  if (HasControl(input)) return blocked;

  const auto lower = LowerASCII(input);
  if (std::ranges::find(kLocalURLs, lower) != std::end(kLocalURLs) || lower == "chrome://settings") {
    return {AddressKind::kURL, {}, lower == "chrome://settings" ? lower + "/" : lower};
  }
  const bool explicit_http = lower.starts_with("https://") || lower.starts_with("http://");
  const bool pairing = (lower.find(kPairMarker) != std::string::npos) || (LowerASCII(DecodePercent(input)).find(kPairMarker) != std::string::npos);
  const auto inspection = NormalizeForInspection(input);
  const auto decoded_inspection = inspection ? NormalizeForInspection(DecodePercent(*inspection)) : std::nullopt;
  const auto contains_credentials = [](const std::optional<std::string>& value) {
    return value && (HasUserinfoText(*value) || ContainsHTTPUserinfo(*value));
  };
  const bool userinfo_text = contains_credentials(inspection) || contains_credentials(decoded_inspection);
  if (!explicit_http && (pairing || userinfo_text || input.starts_with("//") || input.starts_with('\\')))
    return blocked;
  const bool whitespace = HasWhitespace(input);
  const auto after_scheme = explicit_http ? input.substr(input.find("://") + 3) : input;
  const size_t end = after_scheme.find_first_of("/?#");
  const auto raw_authority = after_scheme.substr(0, end);
  const auto scheme_prefix = lower.substr(0, lower.find(':'));
  constexpr std::string_view kRefusedSchemes[] = {"http", "https", "chrome", "about", "javascript",
                                                   "data", "file", "tel", "mailto"};
  if (!explicit_http && lower.find(':') != std::string::npos &&
      std::ranges::find(kRefusedSchemes, scheme_prefix) != std::end(kRefusedSchemes)) return blocked;

  if (!whitespace && input.find('\\') == std::string_view::npos) {
    if (auto authority = ParseAuthority(raw_authority, explicit_http)) {
      const std::string scheme = explicit_http && lower.starts_with("http://") ? "http" : "https";
      const auto suffix = end == std::string_view::npos ? std::string_view{} : after_scheme.substr(end);
      const size_t hash = suffix.find('#');
      const auto path_and_query = suffix.substr(0, hash);
      const size_t query = path_and_query.find('?');
      const auto path = EncodeComponent(path_and_query.substr(0, query), ":@/");
      if (!path) return blocked;
      std::string target = scheme + "://";
      if (!authority->userinfo.empty()) target += authority->userinfo + "@";
      target += authority->host;
      if (authority->port != 0 && authority->port != (scheme == "http" ? 80 : 443))
        target += ":" + std::to_string(authority->port);
      target += path->empty() ? "/" : *path;
      if (query != std::string_view::npos) {
        auto encoded = EncodeComponent(path_and_query.substr(query + 1), ":@/?");
        if (!encoded) return blocked;
        target += "?" + *encoded;
      }
      if (hash != std::string_view::npos) {
        auto encoded = EncodeComponent(suffix.substr(hash + 1), ":@/?");
        if (!encoded) return blocked;
        target += "#" + *encoded;
      }
      const bool open_only = pairing || userinfo_text || !authority->userinfo.empty();
      return {AddressKind::kURL, explicit_http ? std::nullopt : std::optional(scheme), std::move(target),
              !open_only && IsSafeSearchText(input) && LookupLength(input), !open_only, !authority->userinfo.empty()};
    }
  }
  if (explicit_http) return blocked;

  // Without whitespace, malformed address-shaped strings must not fall through to a search.
  if (!whitespace) {
    const auto labels = Labels(input);
    const bool version = labels.size() == 3 && std::ranges::all_of(labels, IsDecimal);
    if (!version && (raw_authority.find_first_of(".@[]\\:") != std::string_view::npos ||
                     DNSName(raw_authority).value_or("").find('.') != std::string::npos ||
                     (IsNumericLabel(input) && !IsDecimal(input))))
      return blocked;
  }
  if (lower.find("://") != std::string::npos && IsScheme(scheme_prefix)) return blocked;
  return {AddressKind::kSearch, {}, std::string(input), IsSafeSearchText(input) && LookupLength(input), true};
}

std::vector<AddressRowRole> PlanAddressRows(const AddressDecision& intent, size_t max_rows,
                                           size_t completions, bool has_action, bool has_place,
                                           size_t ranked) {
  if (intent.kind == AddressKind::kBlocked) return {};
  std::vector<AddressRowRole> rows;
  if (intent.kind == AddressKind::kURL && max_rows) rows.push_back(AddressRowRole::kOpen);
  if (intent.exact_search && rows.size() < max_rows) rows.push_back(AddressRowRole::kSearch);
  size_t remaining = max_rows - rows.size();
  has_action = has_action && remaining > 0;
  remaining -= has_action;
  has_place = has_place && remaining > 0;
  remaining -= has_place;
  const size_t keywords = intent.exact_search ? std::min({size_t{4}, completions, remaining}) : 0;
  rows.insert(rows.end(), keywords, AddressRowRole::kCompletion);
  if (has_action) rows.push_back(AddressRowRole::kAction);
  if (has_place) rows.push_back(AddressRowRole::kPlace);
  rows.insert(rows.end(), std::min(ranked, remaining - keywords), AddressRowRole::kRanked);
  return rows;
}

}  // namespace crescent
