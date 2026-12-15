// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/snapshot/snapshot.h"

#include <algorithm>
#include <cstdio>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>

#include "native/core/sync/json.h"

namespace crescent::snapshot {
namespace {

using sync::Json;

// ---- Text ----

// Drops what has no business in text (C0 controls but tab and newline, DEL, C1 controls); a carriage return becomes a newline unless one follows.
// The input is valid UTF-8 (the JSON parser refuses anything else).
std::string CleanText(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (size_t i = 0; i < s.size(); ++i) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    if (c == '\r') {
      if (i + 1 >= s.size() || s[i + 1] != '\n') out.push_back('\n');
      continue;
    }
    if ((c < 0x20 && c != '\t' && c != '\n') || c == 0x7F) continue;
    if (c == 0xC2 && i + 1 < s.size()) {  // U+0080..U+009F
      const unsigned char d = static_cast<unsigned char>(s[i + 1]);
      if (d >= 0x80 && d <= 0x9F) {
        ++i;
        continue;
      }
    }
    out.push_back(static_cast<char>(c));
  }
  return out;
}

size_t CodePoints(std::string_view s) {
  size_t n = 0;
  for (char c : s) n += (static_cast<unsigned char>(c) & 0xC0) != 0x80;
  return n;
}

// The first `count` code points of `s`, cut after a space when one is near the end.
std::string Prefix(std::string_view s, size_t count) {
  size_t i = 0, seen = 0;
  while (i < s.size() && seen < count) {
    ++i;
    while (i < s.size() && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) ++i;
    ++seen;
  }
  if (i >= s.size()) return std::string(s);  // nothing to cut
  std::string_view head = s.substr(0, i);
  const size_t space = head.find_last_of(" \n\t");
  if (space != std::string_view::npos && space + 40 >= head.size() && space > 0) head = head.substr(0, space);
  return std::string(head);
}

std::string Collapse(std::string_view s) {
  std::string out;
  bool space = false;
  for (char c : s) {
    if (c == ' ' || c == '\n' || c == '\t' || c == '\r' || c == '\f') {
      space = !out.empty();
      continue;
    }
    if (space) out.push_back(' ');
    space = false;
    out.push_back(c);
  }
  return out;
}

// Links to other pages open in new tabs: the copy is shown in a sandboxed frame that may open tabs and nothing else.
constexpr char kNewTab[] = " target=\"_blank\" rel=\"noopener noreferrer\"";

// Nothing but white space (and so nothing to show): an element around it is left out.
bool Blank(std::string_view html) { return html.find_first_not_of(" \n\t") == std::string_view::npos; }

void AppendEscaped(std::string_view s, std::string* out) {
  for (char c : s) {
    switch (c) {
      case '&': *out += "&amp;"; break;
      case '<': *out += "&lt;"; break;
      case '>': *out += "&gt;"; break;
      default: out->push_back(c);
    }
  }
}

std::string Escape(std::string_view s) {
  std::string out;
  AppendEscaped(CleanText(s), &out);
  return out;
}

std::string EscapeAttribute(std::string_view raw) {
  const std::string s = CleanText(raw);
  std::string out;
  out.reserve(s.size());
  for (char c : s) {
    switch (c) {
      case '&': out += "&amp;"; break;
      case '"': out += "&quot;"; break;
      case '\'': out += "&#39;"; break;
      case '<': out += "&lt;"; break;
      case '>': out += "&gt;"; break;
      case '\n': case '\t': out.push_back(' '); break;
      default: out.push_back(c);
    }
  }
  return out;
}

char Lower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }
bool IsAlpha(char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }
bool IsDigit(char c) { return c >= '0' && c <= '9'; }
bool IsAlnum(char c) { return IsAlpha(c) || IsDigit(c); }

// ---- Addresses ----

// An address the copy may link to: absolute http, https or mailto, with no spaces or controls, at most 4096 bytes. The scheme comes back lower case and
// bytes outside ASCII percent-encoded. Empty when it isn't allowed.
// ---- Hosts as a browser reads them ----

// An IPv6 literal (between the brackets): groups of 1–4 hex digits, eight of them, or fewer around one "::". (A browser rewrites it in its
// shortest form; any valid form is the same address.) An embedded IPv4 part is refused: browsers write it as hex.
bool ValidIpv6(std::string_view s) {
  if (s.empty() || s.size() > 45) return false;
  auto groups = [](std::string_view part, int* count) {
    if (part.empty()) return true;
    size_t start = 0;
    while (true) {
      const size_t colon = part.find(':', start);
      const std::string_view group = part.substr(start, colon == std::string_view::npos ? std::string_view::npos : colon - start);
      if (group.empty() || group.size() > 4) return false;
      for (char c : group) if (!IsDigit(c) && !(Lower(c) >= 'a' && Lower(c) <= 'f')) return false;
      ++*count;
      if (colon == std::string_view::npos) return true;
      start = colon + 1;
    }
  };
  const size_t gap = s.find("::");
  int count = 0;
  if (gap == std::string_view::npos) return groups(s, &count) && count == 8;
  if (s.find("::", gap + 1) != std::string_view::npos) return false;
  return groups(s.substr(0, gap), &count) && groups(s.substr(gap + 2), &count) && count <= 7;
}

// Whether a host's last label is a number (WHATWG "ends in a number"): then a browser reads the whole host as an IPv4 address, in decimal, octal or
// hex, with fewer than four parts allowed ("127.1", "0x7f.1", "2130706433").
bool EndsInNumber(std::string_view host) {
  if (!host.empty() && host.back() == '.') host.remove_suffix(1);
  const size_t dot = host.rfind('.');
  const std::string_view last = dot == std::string_view::npos ? host : host.substr(dot + 1);
  if (last.empty()) return false;
  if (last.size() >= 2 && last[0] == '0' && (last[1] == 'x' || last[1] == 'X')) {
    for (char c : last.substr(2)) if (!IsDigit(c) && !(Lower(c) >= 'a' && Lower(c) <= 'f')) return false;
    return true;
  }
  for (char c : last) if (!IsDigit(c)) return false;
  return true;
}

// The one form of an IPv4 address that every reader shows as it opens it: four decimal parts, 0–255, no leading zeros, no trailing dot.
bool CanonicalIpv4(std::string_view host) {
  int parts = 0;
  size_t start = 0;
  while (true) {
    const size_t dot = host.find('.', start);
    const std::string_view part = host.substr(start, dot == std::string_view::npos ? std::string_view::npos : dot - start);
    if (part.empty() || part.size() > 3 || (part.size() > 1 && part[0] == '0')) return false;
    int value = 0;
    for (char c : part) {
      if (!IsDigit(c)) return false;
      value = value * 10 + (c - '0');
    }
    if (value > 255) return false;
    ++parts;
    if (dot == std::string_view::npos) break;
    start = dot + 1;
  }
  return parts == 4;
}

std::string CleanUrl(std::string_view raw, bool web_only) {
  size_t b = 0, e = raw.size();
  while (b < e && (raw[b] == ' ' || raw[b] == '\t' || raw[b] == '\n' || raw[b] == '\r' || raw[b] == '\f')) ++b;
  while (e > b && (raw[e - 1] == ' ' || raw[e - 1] == '\t' || raw[e - 1] == '\n' || raw[e - 1] == '\r' || raw[e - 1] == '\f')) --e;
  const std::string_view url = raw.substr(b, e - b);
  if (url.empty() || url.size() > 4096) return {};
  const size_t colon = url.find(':');
  if (colon == std::string_view::npos || colon == 0 || colon > 10) return {};
  std::string scheme;
  for (size_t i = 0; i < colon; ++i) {
    if (!IsAlpha(url[i])) return {};
    scheme.push_back(Lower(url[i]));
  }
  const bool web = scheme == "http" || scheme == "https";
  if (!web && (web_only || scheme != "mailto")) return {};
  const std::string_view rest = url.substr(colon + 1);
  std::string out = scheme + ":";
  std::string_view tail = rest;
  if (web) {
    if (rest.size() < 3 || rest[0] != '/' || rest[1] != '/') return {};
    // The authority as a browser reads it, written that way, so that the host the copy shows is the host its links open: it ends at "/", "\",
    // "?" or "#"; the host is after the last "@"; escapes of letters, digits, "-", "." and "_" are decoded and lower-cased, and anything else in a
    // host (another escape, a character outside ASCII) is refused. The extractor sends what the browser serialized, which always passes. What is
    // before the "@", a user name or password, is never written: a copy is kept, listed and sent to other devices.
    const std::string_view after = rest.substr(2);
    const size_t end = after.find_first_of("/\\?#");
    const std::string_view authority = after.substr(0, end);
    tail = end == std::string_view::npos ? std::string_view() : after.substr(end);
    const size_t at = authority.rfind('@');
    std::string_view hostport = at == std::string_view::npos ? authority : authority.substr(at + 1);
    std::string_view port;
    std::string host;
    auto hex = [](char x) { return IsDigit(x) ? x - '0' : (Lower(x) >= 'a' && Lower(x) <= 'f') ? Lower(x) - 'a' + 10 : -1; };
    if (!hostport.empty() && hostport[0] == '[') {  // IPv6
      const size_t close = hostport.find(']');
      if (close == std::string_view::npos) return {};
      const std::string_view literal = hostport.substr(1, close - 1);
      if (!ValidIpv6(literal)) return {};
      for (char c : literal) host.push_back(Lower(c));
      host = "[" + host + "]";
      hostport = hostport.substr(close + 1);
      if (!hostport.empty() && hostport[0] != ':') return {};
      if (!hostport.empty()) port = hostport.substr(1);
    } else {
      const size_t colon_at = hostport.rfind(':');
      const std::string_view name = hostport.substr(0, colon_at);
      if (colon_at != std::string_view::npos) port = hostport.substr(colon_at + 1);
      for (size_t i = 0; i < name.size(); ++i) {
        char c = name[i];
        if (c == '%') {
          if (i + 2 >= name.size() || hex(name[i + 1]) < 0 || hex(name[i + 2]) < 0) return {};
          c = static_cast<char>(hex(name[i + 1]) * 16 + hex(name[i + 2]));
          i += 2;
        }
        c = Lower(c);
        if (!IsAlnum(c) && c != '-' && c != '.' && c != '_') return {};
        host.push_back(c);
      }
    }
    if (host.empty() || host.size() > 253) return {};
    // A host that ends in a number is an address: only its plain dotted form, which is how a browser writes it, so the copy shows what opens.
    if (host[0] != '[' && EndsInNumber(host) && !CanonicalIpv4(host)) return {};
    // The port as a browser writes it: a number up to 65535 without leading zeros, and none at all when it is the scheme's default.
    std::string port_text;
    if (!port.empty()) {
      if (port.size() > 5) return {};
      int value = 0;
      for (char c : port) {
        if (!IsDigit(c)) return {};
        value = value * 10 + (c - '0');
      }
      if (value > 65535) return {};
      if (!((scheme == "https" && value == 443) || (scheme == "http" && value == 80))) port_text = std::to_string(value);
    }
    out += "//";
    out += host;
    if (!port_text.empty()) out += ":" + port_text;
  } else if (rest.empty()) {
    return {};
  }
  static const char kHex[] = "0123456789ABCDEF";
  bool path = web;  // a "\" is "/" in the path, as a browser reads it, but not in the query or the fragment
  for (char ch : tail) {
    if (ch == '?' || ch == '#') path = false;
    if (path && ch == '\\') ch = '/';
    const unsigned char c = static_cast<unsigned char>(ch);
    if (c <= 0x20 || c == 0x7F) return {};
    if (c >= 0x80 || c == '"' || c == '<' || c == '>' || c == '`') {
      out.push_back('%');
      out.push_back(kHex[c >> 4]);
      out.push_back(kHex[c & 15]);
    } else {
      out.push_back(static_cast<char>(c));
    }
  }
  if (!web) {
    // A mail client may decode %0A or %0D into a header of its own.
    std::string lower;
    for (char c : out) lower.push_back(Lower(c));
    if (lower.find("%0a") != std::string::npos || lower.find("%0d") != std::string::npos || lower.find("%00") != std::string::npos) return {};
  }
  return out.size() <= 4096 ? out : std::string();
}

std::string HostOf(std::string_view url) {
  const size_t start = url.find("//");
  if (start == std::string_view::npos) return {};
  std::string_view rest = url.substr(start + 2);
  rest = rest.substr(0, rest.find_first_of("/?#"));
  const size_t at = rest.rfind('@');
  if (at != std::string_view::npos) rest = rest.substr(at + 1);
  std::string host;
  for (char c : rest) host.push_back(Lower(c));
  return host;  // the host the link opens, with its port: nothing taken off

}

// A web address without its user name or password, which a file written before CleanUrl dropped them may still name as its source. Any other address
// is returned as it is.
std::string WithoutUserInfo(std::string url) {
  std::string start;
  for (size_t i = 0; i < url.size() && i < 8; ++i) start.push_back(Lower(url[i]));
  if (start.rfind("http://", 0) != 0 && start.rfind("https://", 0) != 0) return url;
  const size_t authority = url.find("//") + 2;
  const size_t end = url.find_first_of("/\\?#", authority);
  const size_t length = (end == std::string::npos ? url.size() : end) - authority;
  const size_t at = std::string_view(url).substr(authority, length).rfind('@');
  if (at != std::string_view::npos) url.erase(authority, at + 1);
  return url;
}

// ---- Dates ----

// Milliseconds since 1970 as ISO 8601 in UTC (second precision), and as the footer's "2026-11-26 10:00 UTC".
void FormatTime(int64_t ms, std::string* iso, std::string* shown) {
  int64_t secs = ms / 1000;
  int64_t days = secs / 86400;
  int64_t rem = secs % 86400;
  // civil_from_days (Howard Hinnant's algorithm).
  days += 719468;
  const int64_t era = days / 146097;
  const int64_t doe = days - era * 146097;
  const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  int64_t y = yoe + era * 400;
  const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const int64_t mp = (5 * doy + 2) / 153;
  const int64_t d = doy - (153 * mp + 2) / 5 + 1;
  const int64_t m = mp < 10 ? mp + 3 : mp - 9;
  if (m <= 2) ++y;
  char buf[64];
  std::snprintf(buf, sizeof buf, "%04lld-%02lld-%02lldT%02lld:%02lld:%02lldZ", static_cast<long long>(y), static_cast<long long>(m),
                static_cast<long long>(d), static_cast<long long>(rem / 3600), static_cast<long long>(rem % 3600 / 60),
                static_cast<long long>(rem % 60));
  *iso = buf;
  std::snprintf(buf, sizeof buf, "%04lld-%02lld-%02lld %02lld:%02lld UTC", static_cast<long long>(y), static_cast<long long>(m),
                static_cast<long long>(d), static_cast<long long>(rem / 3600), static_cast<long long>(rem % 3600 / 60));
  *shown = buf;
}

// YYYY-MM-DD, optionally followed by a time (T or space, hh:mm, :ss, .fraction) and a zone (Z or +hh:mm).
bool LooksLikeIsoDate(std::string_view s) {
  auto digits = [&](size_t at, size_t n) {
    if (at + n > s.size()) return false;
    for (size_t i = 0; i < n; ++i) if (!IsDigit(s[at + i])) return false;
    return true;
  };
  if (!digits(0, 4) || s.size() < 10 || s[4] != '-' || !digits(5, 2) || s[7] != '-' || !digits(8, 2)) return false;
  size_t i = 10;
  if (i == s.size()) return true;
  if ((s[i] != 'T' && s[i] != ' ') || !digits(i + 1, 2) || i + 3 >= s.size() || s[i + 3] != ':' || !digits(i + 4, 2)) return false;
  i += 6;
  if (i < s.size() && s[i] == ':') {
    if (!digits(i + 1, 2)) return false;
    i += 3;
    if (i < s.size() && s[i] == '.') {
      size_t n = 0;
      ++i;
      while (i < s.size() && IsDigit(s[i]) && n < 9) { ++i; ++n; }
      if (n == 0) return false;
    }
  }
  if (i == s.size()) return true;
  if (s[i] == 'Z') return i + 1 == s.size();
  if (s[i] != '+' && s[i] != '-') return false;
  if (!digits(i + 1, 2)) return false;
  i += 3;
  if (i < s.size() && s[i] == ':') ++i;
  return digits(i, 2) && i + 2 == s.size();
}

// ---- Attribute values ----

bool ValidLang(std::string_view s) {  // a BCP 47 shape: letters, then -subtags of letters and digits
  if (s.empty() || s.size() > 35) return false;
  size_t part = 0;
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '-') {
      if (part == 0) return false;
      part = 0;
      continue;
    }
    if (!IsAlnum(s[i]) || ++part > 8) return false;
    if (i < 8 && s.find('-') > i && !IsAlpha(s[i])) return false;  // the first subtag is letters
  }
  return part > 0;
}

bool ValidSyntax(std::string_view s) {  // a code language: c++, objective-c, c#, shell, …
  if (s.empty() || s.size() > 24) return false;
  for (char c : s) if (!IsAlnum(c) && c != '+' && c != '#' && c != '.' && c != '_' && c != '-') return false;
  return true;
}

bool ValidMathValue(std::string_view s) {
  if (s.empty() || s.size() > 32) return false;
  for (char c : s) if (!IsAlnum(c) && c != ' ' && c != '.' && c != '%' && c != '+' && c != '-') return false;
  return true;
}

const std::string* StringAt(const Json& node, const char* key) {
  const Json* v = node.Get(key);
  return v && v->is_string() ? &v->as_string() : nullptr;
}

bool IntAt(const Json& node, const char* key, int64_t* out) {
  const Json* v = node.Get(key);
  if (!v || !v->is_int()) return false;
  *out = v->as_int();
  return true;
}

// ---- Elements ----

enum class Kind {
  kUnknown,
  kTextBlock,   // p and headings: inline content
  kContainer,   // blockquote, section: flow content, inline runs become paragraphs
  kPre,
  kRule,
  kList,
  kListItem,
  kDefinitionList,
  kTerm,
  kDefinition,
  kTable,
  kTableSection,
  kRow,
  kCell,
  kCaption,
  kFigure,
  kFigcaption,
  kDetails,
  kSummary,
  kInline,      // phrasing elements written as themselves (or their alias)
  kLink,
  kBreak,
  kImage,
  kShot,
  kMath,
};

struct ElementInfo {
  Kind kind;
  const char* written;  // the element written
};

const std::map<std::string, ElementInfo, std::less<>>& Elements() {
  static const auto* table = new std::map<std::string, ElementInfo, std::less<>>{
      {"p", {Kind::kTextBlock, "p"}},       {"h1", {Kind::kTextBlock, "h1"}},     {"h2", {Kind::kTextBlock, "h2"}},
      {"h3", {Kind::kTextBlock, "h3"}},     {"h4", {Kind::kTextBlock, "h4"}},     {"h5", {Kind::kTextBlock, "h5"}},
      {"h6", {Kind::kTextBlock, "h6"}},     {"blockquote", {Kind::kContainer, "blockquote"}},
      {"section", {Kind::kContainer, "section"}},
      {"pre", {Kind::kPre, "pre"}},         {"hr", {Kind::kRule, "hr"}},          {"ul", {Kind::kList, "ul"}},
      {"ol", {Kind::kList, "ol"}},          {"li", {Kind::kListItem, "li"}},      {"dl", {Kind::kDefinitionList, "dl"}},
      {"dt", {Kind::kTerm, "dt"}},          {"dd", {Kind::kDefinition, "dd"}},    {"table", {Kind::kTable, "table"}},
      {"thead", {Kind::kTableSection, "thead"}}, {"tbody", {Kind::kTableSection, "tbody"}},
      {"tfoot", {Kind::kTableSection, "tfoot"}}, {"tr", {Kind::kRow, "tr"}},      {"th", {Kind::kCell, "th"}},
      {"td", {Kind::kCell, "td"}},          {"caption", {Kind::kCaption, "caption"}},
      {"figure", {Kind::kFigure, "figure"}}, {"figcaption", {Kind::kFigcaption, "figcaption"}},
      {"details", {Kind::kDetails, "details"}}, {"summary", {Kind::kSummary, "summary"}},
      {"a", {Kind::kLink, "a"}},            {"em", {Kind::kInline, "em"}},        {"i", {Kind::kInline, "em"}},
      {"strong", {Kind::kInline, "strong"}}, {"b", {Kind::kInline, "strong"}},    {"del", {Kind::kInline, "del"}},
      {"s", {Kind::kInline, "del"}},        {"ins", {Kind::kInline, "ins"}},      {"sub", {Kind::kInline, "sub"}},
      {"sup", {Kind::kInline, "sup"}},      {"small", {Kind::kInline, "small"}},  {"mark", {Kind::kInline, "mark"}},
      {"kbd", {Kind::kInline, "kbd"}},      {"cite", {Kind::kInline, "cite"}},    {"q", {Kind::kInline, "q"}},
      {"time", {Kind::kInline, "time"}},    {"abbr", {Kind::kInline, "abbr"}},    {"code", {Kind::kInline, "code"}},
      {"br", {Kind::kBreak, "br"}},         {"img", {Kind::kImage, "img"}},       {"shot", {Kind::kShot, "figure"}},
      {"math", {Kind::kMath, "math"}},
  };
  return *table;
}

// Elements whose content is code or markup, never the page's text: left out with everything in them.
bool Dropped(const Json& node) {
  const std::string* t = node.is_object() ? StringAt(node, "t") : nullptr;
  return t && (*t == "script" || *t == "style" || *t == "template" || *t == "noscript");
}

Kind KindOf(const Json& node, const char** written = nullptr) {
  if (!node.is_object()) return Kind::kUnknown;
  const std::string* t = StringAt(node, "t");
  if (!t) return Kind::kUnknown;
  const auto it = Elements().find(*t);
  if (it == Elements().end()) return Kind::kUnknown;
  if (written) *written = it->second.written;
  return it->second.kind;
}

const Json::Array* Children(const Json& node) {
  const Json* c = node.Get("c");
  return c && c->is_array() ? &c->items() : nullptr;
}

const std::set<std::string, std::less<>>& MathElements() {
  static const auto* set = new std::set<std::string, std::less<>>{
      "annotation", "maction", "menclose", "merror", "mfrac", "mi", "mmultiscripts", "mn", "mo", "mover", "mpadded", "mphantom",
      "mprescripts", "mroot", "mrow", "ms", "mspace", "msqrt", "mstyle", "msub", "msubsup", "msup", "mtable", "mtd", "mtext", "mtr",
      "munder", "munderover", "none", "semantics"};
  return *set;
}

const std::set<std::string, std::less<>>& MathAttributes() {
  static const auto* set = new std::set<std::string, std::less<>>{
      "accent", "accentunder", "columnspan", "depth", "displaystyle", "fence", "form", "height", "largeop", "linethickness", "lspace",
      "mathvariant", "maxsize", "minsize", "movablelimits", "notation", "rowspan", "rspace", "scriptlevel", "separator", "stretchy",
      "symmetric", "voffset", "width"};
  return *set;
}

struct ShotKind {
  const char* code;
  const char* label;
};
constexpr ShotKind kShotKinds[] = {
    {"video", "Video"}, {"canvas", "Drawing"}, {"frame", "Embedded content"}, {"svg", "Graphic"}, {"embed", "Embedded content"},
    {"widget", "Interactive part"}, {"chart", "Chart"}, {"map", "Map"}, {"pdf", "PDF page"}, {"image", "Picture"},
};

// ---- Images ----

struct Slot {
  const Image* image = nullptr;  // the decoded picture, when one with this id was passed and is well-formed
  bool shot = false;
  int order = 0;            // first reference in the document
  int uses = 0;             // references (each writes the picture again)
  bool eligible = false;    // within the counts and, for a shot, the size limits
  bool kept = false;        // encoded and written
  bool reduced = false;     // made smaller to fit the file
  Encoded encoded;
  std::string uri;          // data: URL
  int width = 0;
  int quality = 0;
  bool lossless = false;
};

bool WellFormed(const Image& image) {
  if (image.width <= 0 || image.height <= 0 || image.width > 65536 || image.height > 65536) return false;
  const uint64_t pixels = static_cast<uint64_t>(image.width) * static_cast<uint64_t>(image.height);
  if (pixels > 50'000'000ull) return false;
  return image.rgba.size() == pixels * 4;
}

int ScaledHeight(const Image& image, int width) {
  const int64_t h = (static_cast<int64_t>(image.height) * width + image.width / 2) / image.width;
  return static_cast<int>(std::max<int64_t>(1, h));
}

constexpr int kMaxSide = 16383;  // WEBP_MAX_DIMENSION

bool AllowedMime(const std::string& mime) { return mime == "image/webp" || mime == "image/jpeg" || mime == "image/png"; }

// ---- The document ----

struct Document {
  std::string url;    // cleaned
  std::string base;   // url without its fragment
  std::string title;
  std::string site;
  std::string byline;
  std::string published;
  std::string captured_iso;
  std::string captured_shown;
  std::string lang;
  std::string dir;
  std::string mode = "page";
  std::vector<std::string> notes;  // the extractor's, validated
  const Json::Array* blocks = nullptr;
};

std::string Fragment(const Document& doc, const std::string& raw) {
  if (!raw.empty() && raw[0] == '#') return raw.substr(1);
  const std::string href = CleanUrl(raw, true);  // written as the page's own address is
  if (href.size() > doc.base.size() + 1 && href.compare(0, doc.base.size(), doc.base) == 0 && href[doc.base.size()] == '#')
    return href.substr(doc.base.size() + 1);
  return {};
}

class Writer {
 public:
  Writer(const Document& doc, std::map<std::string, Slot>& slots, const Limits& limits, size_t text_limit, bool measure)
      : doc_(doc), slots_(slots), limits_(limits), text_limit_(text_limit), measure_(measure) {}

  std::string Render(const std::vector<std::string>& notes);

  bool cut() const { return cut_; }
  bool cut_table() const { return cut_table_; }
  size_t text() const { return text_; }
  int order() const { return order_; }
  bool has_content() const { return visible_ || has_image_; }
  // The pictures and screenshots this render referred to (kept or not).
  const std::set<const Slot*>& seen() const { return seen_; }

 private:
  void CollectAnchors(const Json::Array& nodes, int depth);
  std::string AnchorFor(const Json& node);
  std::string CommonAttributes(const Json& node, bool with_id = true);

  void Flow(const Json::Array& nodes, int depth, bool paragraphs, std::string* out);
  void Flow(const std::vector<const Json*>& nodes, int depth, bool paragraphs, std::string* out);
  void FlowNode(const Json& node, int depth, std::string* out);
  void Phrasing(const Json::Array& nodes, int depth, bool in_link, std::string* out);
  void PhrasingNode(const Json& node, int depth, bool in_link, std::string* out);
  void PlainText(const Json& node, int depth, std::string* out);
  void Text(const std::string& s, std::string* out);
  // Markup without text (a break, a rule) counts as one character, so the text limit bounds it too.
  bool Spend(size_t n) {
    if (cut_) return false;
    if (text_ + n > text_limit_) {
      cut_ = true;
      return false;
    }
    text_ += n;
    return true;
  }
  void Table(const Json& node, int depth, std::string* out);
  // A row writes at most max_table_columns columns of its own cells (rowspans from rows above don't count: they add at most as many again).
  void Row(const Json& row, int depth, std::string* out);
  void Picture(const Json& node, std::string* out);
  void Shot(const Json& node, std::string* out);
  void Math(const Json& node, int depth, std::string* out);
  void MathNode(const Json& node, int depth, std::string* out);
  Slot* Use(const std::string& id, bool shot);

  const Document& doc_;
  std::map<std::string, Slot>& slots_;
  const Limits& limits_;
  size_t text_limit_;
  bool measure_;
  size_t text_ = 0;
  bool cut_ = false;
  bool cut_table_ = false;
  bool has_image_ = false;
  bool visible_ = false;  // some text other than white space was written
  std::set<const Slot*> seen_;
  int order_ = 0;
  std::set<std::string> targets_;               // fragments that some link points to
  std::map<std::string, std::string> anchors_;  // fragment -> written id
  std::set<std::string> placed_;                // written ids already on an element
};

void Writer::CollectAnchors(const Json::Array& nodes, int depth) {
  if (depth > limits_.max_depth + 8) return;
  for (const Json& node : nodes) {
    if (!node.is_object()) continue;
    if (KindOf(node) == Kind::kLink) {
      if (const std::string* href = StringAt(node, "href")) {
        const std::string fragment = Fragment(doc_, *href);
        if (!fragment.empty() && fragment.size() <= 256) targets_.insert(fragment);
      }
    }
    if (const Json::Array* c = Children(node)) CollectAnchors(*c, depth + 1);
  }
}

std::string Writer::AnchorFor(const Json& node) {
  const std::string* id = StringAt(node, "id");
  if (!id || id->empty() || !targets_.count(*id)) return {};
  auto it = anchors_.find(*id);
  if (it == anchors_.end()) it = anchors_.emplace(*id, "a" + std::to_string(anchors_.size() + 1)).first;
  if (!placed_.insert(it->second).second) return {};  // an id is written once
  return it->second;
}

std::string Writer::CommonAttributes(const Json& node, bool with_id) {
  std::string out;
  if (with_id) {
    const std::string anchor = AnchorFor(node);
    if (!anchor.empty()) out += " id=\"" + anchor + "\"";
  }
  if (const std::string* lang = StringAt(node, "lang"); lang && ValidLang(*lang)) out += " lang=\"" + *lang + "\"";
  if (const std::string* dir = StringAt(node, "dir"); dir && (*dir == "ltr" || *dir == "rtl" || *dir == "auto")) out += " dir=\"" + *dir + "\"";
  return out;
}

void Writer::Text(const std::string& s, std::string* out) {
  if (cut_ || s.empty()) return;
  const std::string clean = CleanText(s);
  const size_t n = CodePoints(clean);
  if (text_ + n > text_limit_) {
    const size_t room = text_limit_ - text_;
    const std::string head = room > 1 ? Prefix(clean, room - 1) : std::string();
    AppendEscaped(head, out);
    if (room > 0) *out += "\xE2\x80\xA6";  // …, counted
    text_ += CodePoints(head) + (room > 0 ? 1 : 0);
    cut_ = true;
    visible_ = visible_ || room > 0;
    return;
  }
  AppendEscaped(clean, out);
  text_ += n;
  if (!visible_ && clean.find_first_not_of(" \n\t") != std::string::npos) visible_ = true;
}

void Writer::Flow(const Json::Array& nodes, int depth, bool paragraphs, std::string* out) {
  std::vector<const Json*> list;
  list.reserve(nodes.size());
  for (const Json& node : nodes) list.push_back(&node);
  Flow(list, depth, paragraphs, out);
}

void Writer::Flow(const std::vector<const Json*>& nodes, int depth, bool paragraphs, std::string* out) {
  std::string run;  // inline content waiting for its paragraph
  bool run_has_text = false;
  auto flush = [&] {
    if (!run_has_text || Blank(run)) {  // spaces left by elements that wrote nothing are not a paragraph
      run.clear();
      run_has_text = false;
      return;
    }
    if (paragraphs) *out += "<p>" + run + "</p>\n";
    else *out += run;
    run.clear();
    run_has_text = false;
  };
  for (const Json* item : nodes) {
    const Json& node = *item;
    if (cut_) break;
    const Kind kind = KindOf(node);
    const bool inline_node = node.is_string() || kind == Kind::kInline || kind == Kind::kLink || kind == Kind::kBreak ||
                             kind == Kind::kImage || kind == Kind::kMath;
    if (inline_node) {
      if (node.is_string()) {
        if (Collapse(node.as_string()).empty()) {
          if (!run.empty()) run.push_back(' ');
          continue;
        }
      }
      const size_t before = run.size();
      PhrasingNode(node, depth, false, &run);
      if (run.size() > before) run_has_text = true;
      continue;
    }
    if (kind == Kind::kUnknown && node.is_object()) {  // left out, its children kept in its place
      if (Dropped(node)) continue;
      if (const Json::Array* c = Children(node)) {
        if (depth >= limits_.max_depth) {
          std::string text;
          PlainText(node, depth, &text);
          if (!text.empty()) {
            run += text;
            run_has_text = true;
          }
        } else {
          flush();
          Flow(*c, depth + 1, paragraphs, out);
        }
      }
      continue;
    }
    flush();
    FlowNode(node, depth, out);
  }
  flush();
}

void Writer::FlowNode(const Json& node, int depth, std::string* out) {
  const char* written = "";
  const Kind kind = KindOf(node, &written);
  const Json::Array empty;
  const Json::Array& c = Children(node) ? *Children(node) : empty;
  if (depth >= limits_.max_depth && kind != Kind::kRule) {  // too deep: its text, as a paragraph
    std::string text;
    PlainText(node, depth, &text);
    if (!text.empty()) *out += "<p>" + text + "</p>\n";
    return;
  }
  switch (kind) {
    case Kind::kTextBlock:
    case Kind::kTerm:
    case Kind::kSummary:
    case Kind::kCaption:
    case Kind::kFigcaption: {
      const char* tag = kind == Kind::kTextBlock ? written : "p";  // a term, summary or caption out of its place is a paragraph
      std::string inner;
      Phrasing(c, depth + 1, false, &inner);
      if (Collapse(inner).empty()) return;
      *out += std::string("<") + tag + CommonAttributes(node) + ">" + inner + "</" + tag + ">\n";
      return;
    }
    case Kind::kContainer: {
      std::string inner;
      Flow(c, depth + 1, true, &inner);
      if (inner.empty()) return;
      *out += std::string("<") + written + CommonAttributes(node) + ">\n" + inner + "</" + written + ">\n";
      return;
    }
    case Kind::kPre: {
      std::string inner;
      for (const Json& child : c) PlainText(child, depth + 1, &inner);
      if (inner.empty()) return;
      std::string code_attrs;
      if (const std::string* syntax = StringAt(node, "syntax"); syntax && ValidSyntax(*syntax)) code_attrs = " data-lang=\"" + *syntax + "\"";
      *out += "<pre" + CommonAttributes(node) + "><code" + code_attrs + ">" + inner + "</code></pre>\n";
      return;
    }
    case Kind::kRule:
      if (Spend(1)) *out += "<hr>\n";
      return;
    case Kind::kList: {
      std::string items;
      for (const Json& child : c) {
        if (cut_) break;
        if (child.is_string() && Collapse(child.as_string()).empty()) continue;
        std::string item;
        if (KindOf(child) == Kind::kListItem) {
          const Json::Array* cc = Children(child);
          if (cc) Flow(*cc, depth + 2, false, &item);
          if (!Blank(item)) items += "<li" + CommonAttributes(child) + ">" + item + "</li>\n";
        } else {
          Flow(std::vector<const Json*>{&child}, depth + 1, false, &item);
          if (!Blank(item)) items += "<li>" + item + "</li>\n";
        }
      }
      if (items.empty()) return;
      std::string attrs = CommonAttributes(node);
      int64_t start = 0;
      if (std::string(written) == "ol" && IntAt(node, "start", &start) && start != 1 && start >= -1000000 && start <= 1000000)
        attrs += " start=\"" + std::to_string(start) + "\"";
      *out += std::string("<") + written + attrs + ">\n" + items + "</" + written + ">\n";
      return;
    }
    case Kind::kListItem:
    case Kind::kDefinition: {  // out of its list: its content in place
      Flow(c, depth + 1, true, out);
      return;
    }
    case Kind::kDefinitionList: {
      std::string items;
      for (const Json& child : c) {
        if (cut_) break;
        if (child.is_string() && Collapse(child.as_string()).empty()) continue;
        const Kind ck = KindOf(child);
        std::string item;
        const Json::Array* cc = Children(child);
        if (ck == Kind::kTerm) {
          if (cc) Phrasing(*cc, depth + 2, false, &item);
          if (!Collapse(item).empty()) items += "<dt" + CommonAttributes(child) + ">" + item + "</dt>\n";
        } else if (ck == Kind::kDefinition) {
          if (cc) Flow(*cc, depth + 2, false, &item);
          if (!Blank(item)) items += "<dd" + CommonAttributes(child) + ">" + item + "</dd>\n";
        } else {
          Flow(std::vector<const Json*>{&child}, depth + 1, false, &item);
          if (!Blank(item)) items += "<dd>" + item + "</dd>\n";
        }
      }
      if (!items.empty()) *out += "<dl" + CommonAttributes(node) + ">\n" + items + "</dl>\n";
      return;
    }
    case Kind::kTable:
      Table(node, depth, out);
      return;
    case Kind::kTableSection:
    case Kind::kRow:
    case Kind::kCell:  // out of a table: the content in place
      Flow(c, depth + 1, true, out);
      return;
    case Kind::kFigure: {
      std::string inner;
      for (const Json& child : c) {
        if (cut_) break;
        const Kind ck = KindOf(child);
        if (ck == Kind::kFigcaption) {
          std::string caption;
          if (const Json::Array* cc = Children(child)) Phrasing(*cc, depth + 2, false, &caption);
          if (!Collapse(caption).empty()) inner += "<figcaption" + CommonAttributes(child) + ">" + caption + "</figcaption>\n";
        } else {
          Flow(std::vector<const Json*>{&child}, depth + 1, false, &inner);
        }
      }
      if (!inner.empty()) *out += "<figure" + CommonAttributes(node) + ">\n" + inner + "</figure>\n";
      return;
    }
    case Kind::kDetails: {
      std::string summary;
      std::vector<const Json*> rest;
      for (const Json& child : c) {
        if (KindOf(child) == Kind::kSummary && summary.empty()) {
          if (const Json::Array* cc = Children(child)) Phrasing(*cc, depth + 2, false, &summary);
        } else {
          rest.push_back(&child);
        }
      }
      std::string body;
      Flow(rest, depth + 1, true, &body);
      if (Collapse(summary).empty() && body.empty()) return;
      if (Collapse(summary).empty()) summary = "Details";
      const Json* open = node.Get("open");
      *out += "<details" + CommonAttributes(node) + (open && open->is_bool() && open->as_bool() ? " open" : "") + ">\n<summary>" + summary +
              "</summary>\n" + body + "</details>\n";
      return;
    }
    case Kind::kShot:
      Shot(node, out);
      return;
    default: {  // an inline element at block level is handled by Flow; anything else becomes a paragraph of its text
      std::string inner;
      PhrasingNode(node, depth, false, &inner);
      if (!Collapse(inner).empty()) *out += "<p>" + inner + "</p>\n";
      return;
    }
  }
}

void Writer::Phrasing(const Json::Array& nodes, int depth, bool in_link, std::string* out) {
  for (const Json& node : nodes) {
    if (cut_) return;
    PhrasingNode(node, depth, in_link, out);
  }
}

void Writer::PhrasingNode(const Json& node, int depth, bool in_link, std::string* out) {
  if (cut_) return;
  if (node.is_string()) {
    Text(node.as_string(), out);
    return;
  }
  if (!node.is_object()) return;
  if (depth >= limits_.max_depth) {
    PlainText(node, depth, out);
    return;
  }
  const char* written = "";
  const Kind kind = KindOf(node, &written);
  const Json::Array empty;
  const Json::Array& c = Children(node) ? *Children(node) : empty;
  switch (kind) {
    case Kind::kInline: {
      const std::string tag = written;
      std::string attrs = CommonAttributes(node);
      if (tag == "time") {
        if (const std::string* dt = StringAt(node, "datetime"); dt && dt->size() <= 40 && LooksLikeIsoDate(*dt)) attrs += " datetime=\"" + *dt + "\"";
      } else if (tag == "abbr") {
        if (const std::string* title = StringAt(node, "title"); title && !title->empty())
          attrs += " title=\"" + EscapeAttribute(Prefix(*title, 200)) + "\"";
      }
      std::string inner;
      Phrasing(c, depth + 1, in_link, &inner);
      if (Blank(inner)) {
        if (!inner.empty()) out->push_back(' ');
        return;
      }
      *out += "<" + tag + attrs + ">" + inner + "</" + tag + ">";
      return;
    }
    case Kind::kLink: {
      std::string inner;
      const std::string* href = StringAt(node, "href");
      std::string target;
      if (href && !in_link) {
        const std::string fragment = Fragment(doc_, *href);
        if (!fragment.empty()) {
          const auto it = anchors_.find(fragment);
          // the anchor may come later in the document: CollectAnchors only knows that some link wants it, so reserve its id now
          if (it != anchors_.end()) target = "#" + it->second;
          else if (targets_.count(fragment)) target = "#" + anchors_.emplace(fragment, "a" + std::to_string(anchors_.size() + 1)).first->second;
        } else if ((*href)[0] != '#') {
          target = CleanUrl(*href, false);
        }
      }
      Phrasing(c, depth + 1, in_link || !target.empty(), &inner);
      if (Blank(inner)) {
        if (!inner.empty()) out->push_back(' ');
        return;
      }
      if (target.empty()) *out += inner;
      else if (target[0] != '#') *out += "<a href=\"" + EscapeAttribute(target) + "\"" + kNewTab + CommonAttributes(node) + ">" + inner + "</a>";
      else *out += "<a href=\"" + EscapeAttribute(target) + "\"" + CommonAttributes(node) + ">" + inner + "</a>";
      return;
    }
    case Kind::kBreak:
      if (Spend(1)) *out += "<br>";
      return;
    case Kind::kImage:
      Picture(node, out);
      return;
    case Kind::kMath:
      Math(node, depth, out);
      return;
    case Kind::kShot:
      return;  // a screenshot is a block; it has no inline form
    default: {   // a block or an unknown element inside inline content: its inline content in place, set apart by spaces
      if (Dropped(node)) return;
      std::string inner;
      Phrasing(c, depth + 1, in_link, &inner);
      if (inner.empty()) return;
      const bool block = kind != Kind::kUnknown;
      if (block && !out->empty() && out->back() != ' ') out->push_back(' ');
      *out += inner;
      if (block) out->push_back(' ');
      return;
    }
  }
}

// The node's text only: what pre and over-deep content keep. A break is a newline.
void Writer::PlainText(const Json& node, int depth, std::string* out) {
  if (cut_) return;
  if (node.is_string()) {
    Text(node.as_string(), out);
    return;
  }
  if (!node.is_object() || depth > limits_.max_depth + 64) return;
  const Kind kind = KindOf(node);
  if (kind == Kind::kBreak) {
    if (Spend(1)) out->push_back('\n');
    return;
  }
  if (kind == Kind::kImage || kind == Kind::kShot || Dropped(node)) return;
  if (const Json::Array* c = Children(node)) {
    for (const Json& child : *c) PlainText(child, depth + 1, out);
  }
}

void Writer::Table(const Json& node, int depth, std::string* out) {
  const Json::Array* c = Children(node);
  if (!c) return;
  std::string caption;
  std::string body;
  std::string loose;  // rows straight under the table, written in a tbody
  int rows = 0;
  int rows_cut = 0;
  auto row = [&](const Json& r, std::string* into) {
    if (rows >= limits_.max_table_rows) {
      ++rows_cut;
      return;
    }
    const size_t before = into->size();
    Row(r, depth + 2, into);
    if (into->size() > before) ++rows;
  };
  for (const Json& child : *c) {
    if (cut_) break;
    const char* written = "";
    const Kind ck = KindOf(child, &written);
    if (ck == Kind::kCaption && caption.empty()) {
      if (const Json::Array* cc = Children(child)) Phrasing(*cc, depth + 2, false, &caption);
    } else if (ck == Kind::kTableSection) {
      if (!loose.empty()) {
        body += "<tbody>\n" + loose + "</tbody>\n";
        loose.clear();
      }
      std::string section;
      if (const Json::Array* cc = Children(child)) {
        for (const Json& r : *cc) {
          if (KindOf(r) == Kind::kRow) row(r, &section);
        }
      }
      if (!section.empty()) body += std::string("<") + written + ">\n" + section + "</" + written + ">\n";
    } else if (ck == Kind::kRow) {
      row(child, &loose);
    }
  }
  if (!loose.empty()) body += "<tbody>\n" + loose + "</tbody>\n";
  if (body.empty()) return;
  if (rows_cut > 0) cut_table_ = true;
  *out += "<div class=\"cs-table\"><table" + CommonAttributes(node) + ">\n";
  if (!Collapse(caption).empty()) *out += "<caption>" + caption + "</caption>\n";
  *out += body + "</table></div>\n";
}

void Writer::Row(const Json& row, int depth, std::string* out) {
  const Json::Array* c = Children(row);
  if (!c) return;
  std::string cells;
  int columns = 0;
  for (const Json& cell : *c) {
    if (cut_) break;
    const char* written = "";
    if (KindOf(cell, &written) != Kind::kCell) continue;
    int64_t span = 1;
    if (!IntAt(cell, "colspan", &span) || span < 1) span = 1;
    span = std::min<int64_t>(span, limits_.max_table_columns - columns);
    if (span < 1) {
      cut_table_ = true;
      break;
    }
    columns += static_cast<int>(span);
    std::string attrs = CommonAttributes(cell);
    if (span > 1) attrs += " colspan=\"" + std::to_string(span) + "\"";
    int64_t rows = 1;
    if (!IntAt(cell, "rowspan", &rows) || rows < 1) rows = 1;
    rows = std::min<int64_t>(rows, limits_.max_table_rows);
    if (rows > 1) attrs += " rowspan=\"" + std::to_string(rows) + "\"";

    if (std::string(written) == "th") {
      if (const std::string* scope = StringAt(cell, "scope"); scope && (*scope == "row" || *scope == "col" || *scope == "rowgroup" || *scope == "colgroup"))
        attrs += " scope=\"" + *scope + "\"";
    }
    std::string inner;
    if (const Json::Array* cc = Children(cell)) Flow(*cc, depth + 1, false, &inner);
    cells += std::string("<") + written + attrs + ">" + inner + "</" + written + ">";
  }
  if (!cells.empty()) *out += "<tr" + CommonAttributes(row) + ">" + cells + "</tr>\n";
}

// A picture and a screenshot are told apart by kind as well as id: the same id used both ways is two slots, and the image passed for it serves both.
Slot* Writer::Use(const std::string& id, bool shot) {
  const std::string key = (shot ? "s:" : "i:") + id;
  auto it = slots_.find(key);
  if (it == slots_.end()) {
    Slot slot;
    slot.shot = shot;
    slot.order = ++order_;
    it = slots_.emplace(key, std::move(slot)).first;
  }
  if (measure_) ++it->second.uses;
  return &it->second;
}

void Writer::Picture(const Json& node, std::string* out) {
  if (cut_) return;
  const std::string* src = StringAt(node, "src");
  const std::string* alt_raw = StringAt(node, "alt");
  const std::string alt = alt_raw ? Collapse(Prefix(CleanText(*alt_raw), 500)) : std::string();
  auto missing = [&] {
    if (alt.empty()) return;
    std::string text;
    Text("Picture: " + alt, &text);
    if (!text.empty()) *out += "<span class=\"cs-missing\">" + text + "</span>";
  };
  if (!src || src->empty() || src->size() > 64) return missing();
  Slot* slot = Use(*src, false);
  if (measure_) return;  // nothing is encoded yet: measured as kept, which writes no text
  if (!slot->kept) {
    const size_t before = out->size();
    missing();
    // counted when its line was written, or when it has no words to write; a line the text limit cut off counts as nothing
    if (out->size() > before || alt.empty()) seen_.insert(slot);
    return;
  }
  seen_.insert(slot);
  has_image_ = true;
  *out += "<img src=\"" + slot->uri + "\" alt=\"" + EscapeAttribute(alt) + "\" width=\"" + std::to_string(slot->encoded.width) + "\" height=\"" +
          std::to_string(slot->encoded.height) + "\">";
}

void Writer::Shot(const Json& node, std::string* out) {
  if (cut_) return;
  const std::string* src = StringAt(node, "src");
  const std::string* kind_raw = StringAt(node, "kind");
  const ShotKind* kind = &kShotKinds[5];  // widget
  if (kind_raw) {
    for (const ShotKind& k : kShotKinds) if (*kind_raw == k.code) kind = &k;
  }
  const std::string* alt_raw = StringAt(node, "alt");
  const std::string alt = alt_raw ? Collapse(Prefix(CleanText(*alt_raw), 300)) : std::string();
  std::string href;
  if (const std::string* h = StringAt(node, "href")) href = CleanUrl(*h, true);
  if (href.empty()) href = doc_.url;
  Slot* slot = src && !src->empty() && src->size() <= 64 ? Use(*src, true) : nullptr;
  if (slot && measure_) return;  // measured as kept (see Picture)
  std::string label;
  Text(std::string(kind->label) + (alt.empty() ? "" : ": " + alt) + (slot && slot->kept ? "" : " (not kept)"), &label);
  if (label.empty()) return;  // past the text limit: not written, not counted
  if (slot) seen_.insert(slot);
  const std::string link = " \xC2\xB7 <a href=\"" + EscapeAttribute(href) + "\"" + kNewTab + ">Open original</a>";
  if (!slot || !slot->kept) {
    *out += "<p class=\"cs-missing\">" + label + link + "</p>\n";
    return;
  }
  const std::string caption = label + link;
  has_image_ = true;
  *out += std::string("<figure class=\"shot\" data-kind=\"") + kind->code + "\"><img src=\"" + slot->uri + "\" alt=\"" +
          EscapeAttribute(alt.empty() ? kind->label : alt) + "\" width=\"" + std::to_string(slot->encoded.width) + "\" height=\"" +
          std::to_string(slot->encoded.height) + "\"><figcaption>" + caption + "</figcaption></figure>\n";
}

void Writer::Math(const Json& node, int depth, std::string* out) {
  if (cut_) return;
  std::string inner;
  if (const Json::Array* c = Children(node)) {
    for (const Json& child : *c) MathNode(child, depth + 1, &inner);
  }
  if (inner.empty()) return;
  const std::string* display = StringAt(node, "display");
  *out += std::string("<math") + (display && *display == "block" ? " display=\"block\"" : "") + ">" + inner + "</math>";
}

void Writer::MathNode(const Json& node, int depth, std::string* out) {
  if (cut_) return;
  if (node.is_string()) {
    Text(node.as_string(), out);
    return;
  }
  if (!node.is_object()) return;
  const std::string* t = StringAt(node, "t");
  if (!t || !MathElements().count(*t) || depth >= limits_.max_depth) {  // anything else inside math is its text: HTML there would leave the math
    std::string text;
    PlainText(node, depth, &text);
    *out += text;
    return;
  }
  std::string attrs;
  if (*t == "annotation") {
    const std::string* encoding = StringAt(node, "encoding");
    if (!encoding || *encoding != "application/x-tex") return;
    attrs = " encoding=\"application/x-tex\"";
  }
  for (const auto& [key, value] : node.members()) {
    if (!MathAttributes().count(key)) continue;
    if (value.is_string() && ValidMathValue(value.as_string())) attrs += " " + key + "=\"" + value.as_string() + "\"";
    else if (value.is_int() && value.as_int() >= -1000 && value.as_int() <= 1000) attrs += " " + key + "=\"" + std::to_string(value.as_int()) + "\"";
  }
  std::string inner;
  if (const Json::Array* c = Children(node)) {
    for (const Json& child : *c) MathNode(child, depth + 1, &inner);
  }
  *out += "<" + *t + attrs + ">" + inner + "</" + *t + ">";
}

constexpr char kStyle[] =
    ":root{color-scheme:light dark;--bg:#fff;--fg:#1d1d1f;--mute:#6e6e73;--line:#dcdce1;--soft:#f4f4f6;--link:#5b3fd0;--mark:#fff1a6}"
    "@media (prefers-color-scheme:dark){:root{--bg:#141418;--fg:#ececf1;--mute:#9b9ba7;--line:#34343d;--soft:#1f1f26;--link:#b9a6ff;--mark:#5a4b10}}"
    "*{box-sizing:border-box}"
    "html{-webkit-text-size-adjust:100%;text-size-adjust:100%}"
    "body{margin:0;background:var(--bg);color:var(--fg);font:17px/1.6 -apple-system,BlinkMacSystemFont,\"Segoe UI\",system-ui,sans-serif;"
    "overflow-wrap:break-word;padding:0 max(16px,env(safe-area-inset-right)) env(safe-area-inset-bottom) max(16px,env(safe-area-inset-left))}"
    ".cs{max-width:42rem;margin:0 auto;padding:24px 0 48px}"
    ".cs-head{border-bottom:1px solid var(--line);margin-bottom:24px;padding-bottom:12px}"
    ".cs-site,.cs-meta,.cs-note,.cs-foot{color:var(--mute);font-size:14px;margin:4px 0}"
    ".cs-site a{color:inherit;text-decoration:none}"
    ".cs-note{background:var(--soft);border-radius:8px;padding:6px 10px}"
    ".cs-foot{border-top:1px solid var(--line);margin-top:40px;padding-top:12px}"
    "h1,h2,h3,h4,h5,h6{line-height:1.25;margin:1.4em 0 .5em}"
    "h1{font-size:1.9em}h2{font-size:1.45em}h3{font-size:1.2em}h4,h5,h6{font-size:1em}"
    ".cs-head h1{margin:.2em 0 .3em}"
    "p,ul,ol,dl,blockquote,figure,pre,details{margin:0 0 1em}"
    "a{color:var(--link)}"
    "img{max-width:100%;height:auto;border-radius:6px;vertical-align:middle}"
    "figure{margin:1.5em 0}figcaption{color:var(--mute);font-size:14px;margin-top:6px}"
    ".shot img{border:1px solid var(--line)}"
    "pre{background:var(--soft);padding:12px 14px;border-radius:8px;overflow-x:auto;font-size:14px;line-height:1.45;white-space:pre}"
    "code,kbd{font-family:ui-monospace,SFMono-Regular,Menlo,Consolas,monospace;font-size:.9em}"
    ":not(pre)>code{background:var(--soft);padding:.1em .3em;border-radius:4px}"
    "kbd{border:1px solid var(--line);border-radius:4px;padding:0 .3em}"
    "blockquote{padding:0 0 0 1em;border-left:3px solid var(--line);color:var(--mute)}"
    "[dir=rtl] blockquote,blockquote[dir=rtl]{border-left:0;border-right:3px solid var(--line);padding:0 1em 0 0}"
    ".cs-table{overflow-x:auto;margin:0 0 1em}"
    "table{border-collapse:collapse;font-size:15px}th,td{border:1px solid var(--line);padding:6px 10px;text-align:start;vertical-align:top}"
    "th{background:var(--soft)}caption{color:var(--mute);font-size:14px;padding:4px 0;text-align:start}"
    "hr{border:0;border-top:1px solid var(--line);margin:2em 0}"
    "mark{background:var(--mark);color:inherit}"
    "math[display=block]{display:block;overflow-x:auto;margin:1em 0}"
    "summary{cursor:pointer;font-weight:600}"
    "dt{font-weight:600}dd{margin:0 0 .5em 1.2em}"
    ".cs-missing{color:var(--mute);font-style:italic}"
    "p.cs-missing{border:1px dashed var(--line);border-radius:8px;padding:10px 12px}"
    "@media (min-width:700px){body{font-size:18px}}";

std::string NoteText(const std::string& code) {
  if (code == "preview") return "Preview only: the page showed part of this article.";
  if (code == "images-only") return "This PDF has no text, so its pages are kept as pictures.";
  if (code == "shortened") return "Shortened to keep this copy small.";
  if (code == "images-left-out") return "Some pictures were left out to keep this copy small.";
  if (code.rfind("pages:", 0) == 0) {
    const size_t colon = code.find(':', 6);
    return "Pages 1\xE2\x80\x93" + code.substr(6, colon - 6) + " of " + code.substr(colon + 1) + ".";
  }
  return {};
}

bool ValidNote(const std::string& code) {
  if (code == "preview" || code == "images-only" || code == "shortened") return true;
  if (code.rfind("pages:", 0) != 0) return false;
  const size_t colon = code.find(':', 6);
  if (colon == std::string::npos || colon == 6 || colon + 1 == code.size() || code.size() > 24) return false;
  for (size_t i = 6; i < code.size(); ++i) if (i != colon && !IsDigit(code[i])) return false;
  return true;
}

// The text of a node, its children's included.
std::string TextOf(const Json& node) {
  std::string text;
  std::function<void(const Json&, int)> walk = [&](const Json& n, int depth) {
    if (depth > 64) return;
    if (n.is_string()) text += n.as_string();
    else if (const Json::Array* c = Children(n)) for (const Json& x : *c) walk(x, depth + 1);
  };
  walk(node, 0);
  return Collapse(text);
}

// The page's first heading when it is the first thing with text (an h1 or h2), so the header need not repeat the title above it.
std::string FirstHeadingText(const Json::Array& nodes, int depth) {
  if (depth > 6) return {};
  for (const Json& node : nodes) {
    if (node.is_string()) {
      if (!Collapse(node.as_string()).empty()) return {};
      continue;
    }
    const char* written = "";
    const Kind kind = KindOf(node, &written);
    if (kind == Kind::kImage || kind == Kind::kShot) return {};
    if (TextOf(node).empty()) continue;  // nothing to read: look past it
    if (kind == Kind::kTextBlock) {
      const std::string tag = written;
      return tag == "h1" || tag == "h2" ? TextOf(node) : std::string();
    }
    if (kind == Kind::kContainer || kind == Kind::kUnknown) {
      if (const Json::Array* c = Children(node)) return FirstHeadingText(*c, depth + 1);
    }
    return {};
  }
  return {};
}

std::string Writer::Render(const std::vector<std::string>& notes) {
  text_ = 0;
  cut_ = false;
  cut_table_ = false;
  has_image_ = false;
  visible_ = false;
  seen_.clear();
  anchors_.clear();
  placed_.clear();
  targets_.clear();
  CollectAnchors(*doc_.blocks, 0);

  std::string body;
  Flow(*doc_.blocks, 0, true, &body);

  std::vector<std::string> shown = notes;
  if ((cut_ || cut_table_) && std::find(shown.begin(), shown.end(), "shortened") == shown.end()) shown.push_back("shortened");
  for (const Slot* slot : seen_) {
    if (!slot->kept && slot->image) {  // passed, but over a limit or the cap, or the caller had no room for it
      shown.push_back("images-left-out");
      break;
    }
  }

  std::string html;
  html.reserve(body.size() + 8192);
  html += "<!doctype html>\n<html";
  if (!doc_.lang.empty()) html += " lang=\"" + doc_.lang + "\"";
  if (!doc_.dir.empty()) html += " dir=\"" + doc_.dir + "\"";
  html += ">\n<head>\n<meta charset=\"utf-8\">\n";
  html += "<meta http-equiv=\"Content-Security-Policy\" content=\"default-src 'none'; img-src data:; style-src 'unsafe-inline'; base-uri 'none'; form-action 'none'\">\n";
  html += "<meta name=\"crescent-snapshot\" content=\"" + std::to_string(kFormatMajor) + "." + std::to_string(kFormatMinor) + "\">\n";
  html += "<meta name=\"crescent-source\" content=\"" + EscapeAttribute(doc_.url) + "\">\n";
  html += "<meta name=\"crescent-captured\" content=\"" + doc_.captured_iso + "\">\n";
  html += "<meta name=\"crescent-mode\" content=\"" + doc_.mode + "\">\n";
  if (!doc_.site.empty()) html += "<meta name=\"crescent-site\" content=\"" + EscapeAttribute(doc_.site) + "\">\n";
  html += "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1, viewport-fit=cover\">\n";
  html += "<meta name=\"color-scheme\" content=\"light dark\">\n<meta name=\"referrer\" content=\"no-referrer\">\n";
  html += "<title>" + Escape(doc_.title.empty() ? HostOf(doc_.url) : doc_.title) + "</title>\n";
  html += std::string("<style>") + kStyle + "</style>\n</head>\n<body>\n<div class=\"cs\">\n";

  const std::string host = HostOf(doc_.url);
  html += "<header class=\"cs-head\">\n<p class=\"cs-site\"><a href=\"" + EscapeAttribute(doc_.url) + "\"" + kNewTab + ">" +
          Escape(doc_.site.empty() ? host : doc_.site) + "</a></p>\n";
  if (!doc_.title.empty() && FirstHeadingText(*doc_.blocks, 0) != Collapse(doc_.title)) html += "<h1>" + Escape(doc_.title) + "</h1>\n";
  if (!doc_.byline.empty() || !doc_.published.empty()) {
    html += "<p class=\"cs-meta\">";
    if (!doc_.byline.empty()) html += Escape(doc_.byline);
    if (!doc_.byline.empty() && !doc_.published.empty()) html += " \xC2\xB7 ";
    if (!doc_.published.empty()) {
      // A machine date shows as its day (2026-11-20); the whole of it stays in datetime.
      if (LooksLikeIsoDate(doc_.published)) html += "<time datetime=\"" + doc_.published + "\">" + Escape(doc_.published.substr(0, 10)) + "</time>";
      else html += Escape(doc_.published);
    }
    html += "</p>\n";
  }
  for (const std::string& note : shown) {
    const std::string text = NoteText(note);
    if (!text.empty()) html += "<p class=\"cs-note\">" + Escape(text) + "</p>\n";
  }
  html += "</header>\n<main><article>\n" + body + "</article></main>\n";
  html += "<footer class=\"cs-foot\">Saved <time datetime=\"" + doc_.captured_iso + "\">" + doc_.captured_shown + "</time> from <a href=\"" +
          EscapeAttribute(doc_.url) + "\"" + kNewTab + ">" + Escape(host) + "</a></footer>\n</div>\n</body>\n</html>\n";
  return html;
}

// ---- Encoding and the budget ----

class Budget {
 public:
  Budget(Encoder& encoder, const Limits& limits) : encoder_(encoder), limits_(limits) {}

  // Encodes a slot at a width and quality (lossless allowed for a graphic): true when it fits its own cap.
  bool EncodeAt(Slot& slot, int width, int quality, bool allow_lossless) {
    const Image& image = *slot.image;
    width = std::min(width, image.width);
    // WebP's sides are at most 16383 pixels: a very tall picture is made narrower until its height fits.
    if (ScaledHeight(image, width) > kMaxSide) width = std::max(1, static_cast<int>(static_cast<int64_t>(image.width) * kMaxSide / image.height));
    Encoded lossy;
    const bool lossy_ok = encoder_.Encode(image, width, quality, false, &lossy) && Valid(lossy);
    Encoded chosen;
    bool lossless = false;
    if (allow_lossless && image.kind == ImageKind::kGraphic) {
      Encoded exact;
      if (encoder_.Encode(image, width, 100, true, &exact) && Valid(exact) && (!lossy_ok || exact.bytes.size() <= lossy.bytes.size() * 3)) {
        chosen = std::move(exact);
        lossless = true;
      }
    }
    if (!lossless) {
      if (!lossy_ok) return false;
      chosen = std::move(lossy);
    }
    const size_t cap = slot.shot ? limits_.max_shot_bytes : limits_.max_image_bytes;
    if (chosen.bytes.size() > cap) return false;
    slot.encoded = std::move(chosen);
    slot.uri = "data:" + slot.encoded.mime + ";base64," + Base64(slot.encoded.bytes);
    slot.width = width;
    slot.quality = lossless ? 100 : quality;
    slot.lossless = lossless;
    slot.kept = true;
    return true;
  }

  // The first encoding: the starting width and quality, then down the ladders until the image fits its own cap; left out when it never does.
  void First(Slot& slot) {
    for (int quality : Qualities(true)) {
      if (EncodeAt(slot, limits_.width, quality, quality == limits_.quality)) return;
    }
    for (int width : Widths()) {
      if (EncodeAt(slot, width, limits_.min_quality, false)) return;
    }
    // Still over its own cap (a very tall picture): narrower, down to 100 pixels, before leaving it out.
    for (int width = limits_.min_width / 2; width >= 100; width /= 2) {
      if (EncodeAt(slot, width, limits_.min_quality, false)) return;
    }
    slot.kept = false;
  }

  std::vector<int> Qualities(bool with_start) const {
    std::vector<int> q;
    if (with_start) q.push_back(limits_.quality);
    const int span = limits_.quality - limits_.min_quality;
    for (int k = 1; k <= 3 && span > 0; ++k) q.push_back(limits_.quality - span * k / 3);
    return q;
  }
  std::vector<int> Widths() const {
    std::vector<int> w;
    const int span = limits_.width - limits_.min_width;
    for (int k = 1; k <= 2 && span > 0; ++k) w.push_back(limits_.width - span * k / 2);
    return w;
  }

 private:
  static bool Valid(const Encoded& e) { return !e.bytes.empty() && AllowedMime(e.mime) && e.width > 0 && e.height > 0; }

  Encoder& encoder_;
  const Limits& limits_;
};

}  // namespace

std::string Base64(std::string_view bytes) {
  static const char kTable[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve((bytes.size() + 2) / 3 * 4);
  size_t i = 0;
  for (; i + 2 < bytes.size(); i += 3) {
    const uint32_t n = (static_cast<uint8_t>(bytes[i]) << 16) | (static_cast<uint8_t>(bytes[i + 1]) << 8) | static_cast<uint8_t>(bytes[i + 2]);
    out.push_back(kTable[(n >> 18) & 63]);
    out.push_back(kTable[(n >> 12) & 63]);
    out.push_back(kTable[(n >> 6) & 63]);
    out.push_back(kTable[n & 63]);
  }
  if (i + 1 == bytes.size()) {
    const uint32_t n = static_cast<uint8_t>(bytes[i]) << 16;
    out.push_back(kTable[(n >> 18) & 63]);
    out.push_back(kTable[(n >> 12) & 63]);
    out += "==";
  } else if (i + 2 == bytes.size()) {
    const uint32_t n = (static_cast<uint8_t>(bytes[i]) << 16) | (static_cast<uint8_t>(bytes[i + 1]) << 8);
    out.push_back(kTable[(n >> 18) & 63]);
    out.push_back(kTable[(n >> 12) & 63]);
    out.push_back(kTable[(n >> 6) & 63]);
    out.push_back('=');
  }
  return out;
}

Result Write(std::string_view extract_json, const std::vector<Image>& images, Encoder& encoder, const Limits& limits) {
  Result result;
  auto fail = [&](const char* code) {
    result = Result();
    result.error = code;
    return result;
  };
  if (extract_json.size() > 64u * 1024 * 1024) return fail("BAD_INPUT");
  Json root;
  try {
    sync::ParseOptions options;
    options.max_depth = 260;  // 128 nested elements (an element is an object and its "c" array) under the top object and its blocks
    root = sync::ParseJson(std::string(extract_json), options);
  } catch (const sync::ProtocolError&) {
    return fail("BAD_INPUT");
  }
  if (!root.is_object()) return fail("BAD_INPUT");
  int64_t version = 0;
  if (!IntAt(root, "v", &version)) return fail("BAD_INPUT");
  if (version > kInputVersion) return fail("BAD_VERSION");
  if (version != kInputVersion) return fail("BAD_INPUT");

  Document doc;
  const std::string* url = StringAt(root, "url");
  if (!url) return fail("BAD_INPUT");
  doc.url = CleanUrl(*url, true);
  if (doc.url.empty()) return fail("BAD_INPUT");
  doc.base = doc.url.substr(0, doc.url.find('#'));
  const Json* blocks = root.Get("blocks");
  if (!blocks || !blocks->is_array()) return fail("BAD_INPUT");
  doc.blocks = &blocks->items();
  int64_t captured = 0;
  if (!IntAt(root, "capturedAt", &captured) || captured < 0 || captured > 253402300799999LL) return fail("BAD_INPUT");  // through year 9999
  FormatTime(captured, &doc.captured_iso, &doc.captured_shown);
  const std::string* title = StringAt(root, "title");
  if (!title) return fail("BAD_INPUT");
  doc.title = Collapse(Prefix(CleanText(*title), 1000));
  if (const std::string* s = StringAt(root, "site")) doc.site = Collapse(Prefix(CleanText(*s), 200));
  if (const std::string* s = StringAt(root, "byline")) doc.byline = Collapse(Prefix(CleanText(*s), 300));
  if (const std::string* s = StringAt(root, "published")) doc.published = Collapse(Prefix(CleanText(*s), 64));
  if (const std::string* s = StringAt(root, "lang"); s && ValidLang(*s)) doc.lang = *s;
  if (const std::string* s = StringAt(root, "dir"); s && (*s == "ltr" || *s == "rtl" || *s == "auto")) doc.dir = *s;
  if (const std::string* s = StringAt(root, "mode")) {
    if (*s != "page" && *s != "reader") return fail("BAD_INPUT");
    doc.mode = *s;
  }
  if (const Json* notes = root.Get("notes"); notes && notes->is_array()) {
    for (const Json& n : notes->items()) {
      if (n.is_string() && ValidNote(n.as_string()) && std::find(doc.notes.begin(), doc.notes.end(), n.as_string()) == doc.notes.end())
        doc.notes.push_back(n.as_string());
    }
  }

  // The images by id; the first one passed wins.
  std::map<std::string, const Image*> by_id;
  for (const Image& image : images) {
    if (!image.id.empty() && (image.left_out || WellFormed(image))) by_id.emplace(image.id, &image);
  }

  // Which images the document uses, in order (a measuring pass writes no image).
  std::map<std::string, Slot> slots;
  {
    Writer measure(doc, slots, limits, limits.max_text, true);
    measure.Render(doc.notes);
  }
  std::vector<Slot*> order;
  for (auto& [key, slot] : slots) {
    const auto it = by_id.find(key.substr(2));
    if (it != by_id.end()) slot.image = it->second;
    order.push_back(&slot);
  }
  std::sort(order.begin(), order.end(), [](const Slot* a, const Slot* b) { return a->order < b->order; });

  Budget budget(encoder, limits);
  int pictures = 0, shots = 0;
  int64_t shot_pixels = 0;
  for (Slot* slot : order) {
    if (!slot->image || slot->image->left_out) continue;
    if (slot->shot) {
      if (shots >= limits.max_shots) continue;
      const int width = std::min(limits.width, slot->image->width);
      const int height = ScaledHeight(*slot->image, width);
      if (height > limits.max_shot_height || shot_pixels + static_cast<int64_t>(width) * height > limits.max_shot_pixels) continue;
      budget.First(*slot);
      if (slot->kept) {
        ++shots;
        shot_pixels += static_cast<int64_t>(slot->encoded.width) * slot->encoded.height;
      }
    } else {
      if (pictures >= limits.max_images) continue;
      budget.First(*slot);
      if (slot->kept) ++pictures;
    }
  }

  size_t text_limit = limits.max_text;
  bool reduced = false;
  auto render = [&](Writer& writer) { return writer.Render(doc.notes); };
  auto images_bytes = [&] {
    size_t n = 0;
    for (const Slot* slot : order) if (slot->kept) n += slot->uri.size() * static_cast<size_t>(std::max(1, slot->uses));
    return n;
  };

  auto writer = std::make_unique<Writer>(doc, slots, limits, text_limit, false);
  std::string html = render(*writer);
  const auto fits = [&] { return html.size() <= limits.max_bytes; };
  if (!fits()) {
    // 1. lower quality, 2. narrower images: the largest first, re-rendering only when the estimate says it may fit
    const size_t fixed = html.size() - images_bytes();
    auto shrink = [&](int width, int quality) {
      std::vector<Slot*> kept;
      for (Slot* slot : order) if (slot->kept) kept.push_back(slot);
      std::sort(kept.begin(), kept.end(), [](const Slot* a, const Slot* b) { return a->uri.size() > b->uri.size(); });
      for (Slot* slot : kept) {
        if (fixed + images_bytes() <= limits.max_bytes) break;
        const int target_width = std::min(width, slot->image->width);
        if (!slot->lossless && slot->quality <= quality && slot->width <= target_width) continue;
        Slot copy = *slot;
        if (budget.EncodeAt(copy, target_width, quality, false) && copy.uri.size() < slot->uri.size()) {
          *slot = std::move(copy);
          slot->reduced = true;
          reduced = true;
        }
      }
      html = render(*writer);
      return fits();
    };
    bool done = false;
    for (int quality : budget.Qualities(false)) {
      if ((done = shrink(limits.width, quality))) break;
    }
    if (!done) {
      for (int width : budget.Widths()) {
        if ((done = shrink(width, limits.min_quality))) break;
      }
    }
    // 3. leave out the images lowest on the page
    if (!done) {
      for (auto it = order.rbegin(); it != order.rend() && !done; ++it) {
        if (!(*it)->kept) continue;
        (*it)->kept = false;
        (*it)->uri.clear();
        if (fixed + images_bytes() > limits.max_bytes) continue;
        html = render(*writer);
        done = fits();
      }
      if (!done) {
        html = render(*writer);
        done = fits();
      }
    }
    // 4. cut the text
    while (!done && text_limit > 0) {
      text_limit = text_limit * 3 / 4;
      writer = std::make_unique<Writer>(doc, slots, limits, text_limit, false);
      html = render(*writer);
      done = fits();
    }
    if (!done) return fail("TOO_LARGE");
  }
  if (!writer->has_content()) return fail("NO_CONTENT");

  result.ok = true;
  result.html = std::move(html);
  result.notes = doc.notes;
  if (writer->cut() || writer->cut_table()) {
    if (std::find(result.notes.begin(), result.notes.end(), "shortened") == result.notes.end()) result.notes.push_back("shortened");
  }
  bool left_out = false;
  for (const Slot* slot : writer->seen()) {
    if (slot->kept) (slot->shot ? result.shots : result.images)++;
    else ++result.left_out;
    left_out = left_out || (!slot->kept && slot->image);
  }
  if (left_out) result.notes.push_back("images-left-out");
  if (reduced) result.notes.push_back("images-reduced");
  result.text = writer->text();
  return result;
}

namespace {

std::string DecodeEntities(std::string_view s) {
  std::string out;
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] != '&') {
      out.push_back(s[i]);
      continue;
    }
    const std::string_view rest = s.substr(i);
    if (rest.rfind("&amp;", 0) == 0) { out.push_back('&'); i += 4; }
    else if (rest.rfind("&quot;", 0) == 0) { out.push_back('"'); i += 5; }
    else if (rest.rfind("&#39;", 0) == 0) { out.push_back('\''); i += 4; }
    else if (rest.rfind("&lt;", 0) == 0) { out.push_back('<'); i += 3; }
    else if (rest.rfind("&gt;", 0) == 0) { out.push_back('>'); i += 3; }
    else out.push_back('&');
  }
  return out;
}

// The content of <meta name="NAME" content="…"> as this writer puts it in the head.
bool MetaContent(std::string_view head, std::string_view name, std::string* out) {
  const std::string open = "<meta name=\"" + std::string(name) + "\" content=\"";
  const size_t at = head.find(open);
  if (at == std::string_view::npos) return false;
  const size_t start = at + open.size();
  const size_t end = head.find('"', start);
  if (end == std::string_view::npos) return false;
  *out = DecodeEntities(head.substr(start, end - start));
  return true;
}

}  // namespace

Info Inspect(std::string_view html) {
  Info info;
  const size_t head_end = html.substr(0, 128 * 1024).find("</head>");
  if (head_end == std::string_view::npos) return info;
  const std::string_view head = html.substr(0, head_end);
  std::string version;
  if (!MetaContent(head, "crescent-snapshot", &version)) return info;
  const size_t dot = version.find('.');
  if (dot == std::string::npos || dot == 0 || dot > 4 || dot + 1 == version.size() || version.size() - dot - 1 > 4) return info;
  int major = 0, minor = 0;
  for (size_t i = 0; i < version.size(); ++i) {
    if (i == dot) continue;
    if (!IsDigit(version[i])) return info;
    int& part = i < dot ? major : minor;
    part = part * 10 + (version[i] - '0');
  }
  info.ok = true;
  info.major = major;
  info.minor = minor;
  info.can_show = major == kFormatMajor;
  if (MetaContent(head, "crescent-source", &info.source)) info.source = WithoutUserInfo(std::move(info.source));
  MetaContent(head, "crescent-captured", &info.captured);
  MetaContent(head, "crescent-site", &info.site);
  MetaContent(head, "crescent-mode", &info.mode);
  const size_t title = head.find("<title>");
  if (title != std::string_view::npos) {
    const size_t end = head.find("</title>", title);
    if (end != std::string_view::npos) info.title = DecodeEntities(head.substr(title + 7, end - title - 7));
  }
  return info;
}

}  // namespace crescent::snapshot
