// Copyright 2026 Crescent Authors. MIT License.
// SuperBoost folders: see boost_files.h.
#include "native/core/config/boost_files.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <utility>

#include "native/core/config/commands_map.h"  // ShownText, TrimTitleText, HasControlCharacter, kMaxCommandTitleBytes
#include "native/core/config/entry_id.h"
#include "native/core/config/internal.h"    // ValidUtf8, AppendUtf8
#include "native/core/config/links_map.h"   // SiteMatches
#include "native/core/config/migrations.h"  // Sha256Hex
#include "native/core/config/toml.h"

namespace crescent::config {

namespace {

// ---- Characters ----

bool IsDigit(char c) { return c >= '0' && c <= '9'; }
bool IsAlpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
bool IsAlnum(char c) { return IsAlpha(c) || IsDigit(c); }

int HexValue(char c) {
  if (IsDigit(c)) return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

std::string Lower(std::string_view text) {
  std::string out(text);
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
  }
  return out;
}

std::string Quoted(std::string_view text) { return "\"" + ShownText(text) + "\""; }

// ---- A CSS tokenizer ----
// CSS Syntax Module Level 3, as far as knowing what a stylesheet fetches needs.

enum class CssType { kSpace, kString, kBadString, kIdent, kFunction, kUrl, kBadUrl, kAtKeyword, kName, kDelim, kEnd };

struct CssToken {
  CssType type = CssType::kEnd;
  std::string text;  // the value of a string or a URL; the name of an ident, function or at-keyword; escapes read
  char delim = 0;    // kDelim
  size_t line = 1;
  bool unclosed = false;  // a string or a URL that the text ends inside of
};

bool IsCssSpace(char c) { return c == ' ' || c == '\t' || c == '\n'; }
bool IsNameChar(char c) { return IsAlnum(c) || c == '_' || c == '-' || static_cast<unsigned char>(c) >= 0x80; }

class CssTokens {
 public:
  // The input preprocessing of a browser: CRLF, CR and FF become LF, NUL becomes U+FFFD, and a byte order mark goes. (A surrogate is not UTF-8, and a text
  // that holds one does not get here.)
  explicit CssTokens(std::string_view css) {
    if (css.starts_with("\xEF\xBB\xBF")) css.remove_prefix(3);
    s_.reserve(css.size());
    for (size_t i = 0; i < css.size(); ++i) {
      if (css[i] == '\r') {
        s_.push_back('\n');
        if (i + 1 < css.size() && css[i + 1] == '\n') ++i;
      } else if (css[i] == '\0') {
        internal::AppendUtf8(&s_, 0xFFFD);
      } else {
        s_.push_back(css[i] == '\f' ? '\n' : css[i]);
      }
    }
  }

  bool unclosed_comment() const { return unclosed_comment_; }

  CssToken Next() {
    while (Starts("/*")) {
      const size_t end = s_.find("*/", pos_ + 2);
      unclosed_comment_ = end == std::string::npos;
      AdvanceTo(end == std::string::npos ? s_.size() : end + 2);
    }
    CssToken token;
    token.line = line_;
    if (pos_ >= s_.size()) return token;
    const char c = s_[pos_];
    if (IsCssSpace(c)) {
      SkipSpace();
      token.type = CssType::kSpace;
    } else if (c == '"' || c == '\'') {
      String(c, &token);
    } else if (c == '@' && StartsName(pos_ + 1)) {
      ++pos_;
      token.type = CssType::kAtKeyword;
      token.text = Name();
    } else if (c == '#' && (pos_ + 1 < s_.size() && (IsNameChar(s_[pos_ + 1]) || IsEscape(pos_ + 1)))) {
      ++pos_;
      token.type = CssType::kName;
      token.text = Name();
    } else if (IsNameChar(c) || IsEscape(pos_)) {
      // Numbers come through here too: "1url(" is one name to a browser (a dimension), not the url function.
      token.text = Name();
      if (pos_ < s_.size() && s_[pos_] == '(') {
        ++pos_;
        token.type = CssType::kFunction;
        if (Lower(token.text) == "url") {
          size_t look = pos_;
          while (look < s_.size() && IsCssSpace(s_[look])) ++look;
          if (look >= s_.size() || (s_[look] != '"' && s_[look] != '\'')) Url(&token);
        }
      } else {
        token.type = CssType::kIdent;
      }
    } else {
      token.type = CssType::kDelim;
      token.delim = c;
      ++pos_;
    }
    return token;
  }

 private:
  bool Starts(std::string_view what) const { return std::string_view(s_).substr(pos_).starts_with(what); }
  bool IsEscape(size_t at) const { return at < s_.size() && s_[at] == '\\' && (at + 1 >= s_.size() || s_[at + 1] != '\n'); }
  bool StartsName(size_t at) const { return at < s_.size() && (IsNameChar(s_[at]) || IsEscape(at)); }
  void AdvanceTo(size_t end) {
    line_ += static_cast<size_t>(std::count(s_.begin() + static_cast<std::ptrdiff_t>(pos_), s_.begin() + static_cast<std::ptrdiff_t>(end), '\n'));
    pos_ = end;
  }
  void SkipSpace() {
    while (pos_ < s_.size() && IsCssSpace(s_[pos_])) {
      if (s_[pos_] == '\n') ++line_;
      ++pos_;
    }
  }

  // At the character after a backslash.
  void Escape(std::string* out) {
    if (pos_ >= s_.size()) {
      internal::AppendUtf8(out, 0xFFFD);
      return;
    }
    uint32_t code = 0;
    size_t digits = 0;
    while (digits < 6 && pos_ < s_.size() && HexValue(s_[pos_]) >= 0) {
      code = code * 16 + static_cast<uint32_t>(HexValue(s_[pos_]));
      ++pos_;
      ++digits;
    }
    if (digits == 0) {
      out->push_back(s_[pos_]);
      ++pos_;
      return;
    }
    if (pos_ < s_.size() && IsCssSpace(s_[pos_])) {  // one space ends a hex escape and is part of it
      if (s_[pos_] == '\n') ++line_;
      ++pos_;
    }
    if (code == 0 || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF)) code = 0xFFFD;
    internal::AppendUtf8(out, code);
  }

  std::string Name() {
    std::string out;
    while (pos_ < s_.size()) {
      if (IsNameChar(s_[pos_])) {
        out.push_back(s_[pos_++]);
      } else if (IsEscape(pos_)) {
        ++pos_;
        Escape(&out);
      } else {
        break;
      }
    }
    return out;
  }

  void String(char quote, CssToken* token) {
    token->type = CssType::kString;
    ++pos_;
    while (pos_ < s_.size()) {
      const char c = s_[pos_];
      if (c == quote) {
        ++pos_;
        return;
      }
      if (c == '\n') {  // the string is broken, and the line break is not part of it
        token->type = CssType::kBadString;
        return;
      }
      ++pos_;
      if (c != '\\') {
        token->text.push_back(c);
      } else if (pos_ < s_.size()) {
        if (s_[pos_] == '\n') {
          ++pos_;
          ++line_;
        } else {
          Escape(&token->text);
        }
      }
    }
    token->unclosed = true;
  }

  // After "url(" when no quote follows.
  void Url(CssToken* token) {
    token->type = CssType::kUrl;
    token->text.clear();
    SkipSpace();
    while (pos_ < s_.size()) {
      const char c = s_[pos_];
      if (c == ')') {
        ++pos_;
        return;
      }
      if (IsCssSpace(c)) {
        SkipSpace();
        if (pos_ >= s_.size()) break;
        if (s_[pos_] == ')') {
          ++pos_;
          return;
        }
        return BadUrl(token);
      }
      const unsigned char byte = static_cast<unsigned char>(c);
      if (c == '"' || c == '\'' || c == '(' || (byte >= 1 && byte <= 8) || byte == 0x0B || (byte >= 0x0E && byte <= 0x1F) || byte == 0x7F) return BadUrl(token);
      if (c == '\\') {
        if (!IsEscape(pos_)) return BadUrl(token);
        ++pos_;
        Escape(&token->text);
        continue;
      }
      token->text.push_back(c);
      ++pos_;
    }
    token->unclosed = true;
  }

  // Up to the ")" that ends it, so that nothing inside is read as a token.
  void BadUrl(CssToken* token) {
    token->type = CssType::kBadUrl;
    token->text.clear();
    std::string skipped;
    while (pos_ < s_.size()) {
      const char c = s_[pos_];
      if (IsEscape(pos_)) {
        ++pos_;
        Escape(&skipped);
        continue;
      }
      ++pos_;
      if (c == ')') return;
      if (c == '\n') ++line_;
    }
    token->unclosed = true;
  }

  std::string s_;
  size_t pos_ = 0;
  size_t line_ = 1;
  bool unclosed_comment_ = false;
};

// ---- Addresses ----

// An address as a URL parser first sees it: without the controls and spaces at the ends, and without any tab or line break.
std::string CleanAddress(std::string_view address) {
  while (!address.empty() && static_cast<unsigned char>(address.front()) <= 0x20) address.remove_prefix(1);
  while (!address.empty() && static_cast<unsigned char>(address.back()) <= 0x20) address.remove_suffix(1);
  std::string out;
  for (const char c : address) {
    if (c != '\t' && c != '\n' && c != '\r') out.push_back(c);
  }
  return out;
}

// The scheme of an address, lowercase; empty for a relative one.
std::string SchemeOf(std::string_view address) {
  if (address.empty() || !IsAlpha(address.front())) return std::string();
  for (size_t i = 1; i < address.size(); ++i) {
    const char c = address[i];
    if (c == ':') return Lower(address.substr(0, i));
    if (!IsAlnum(c) && c != '+' && c != '-' && c != '.') break;
  }
  return std::string();
}

bool IsSlash(char c) { return c == '/' || c == '\\'; }  // a URL parser reads "\" as "/" for web addresses

// The host of "//user@host:port/..." from after its slashes, lowercase.
std::string AuthorityHost(std::string_view rest) {
  rest = rest.substr(0, rest.find_first_of("/\\?#"));
  const size_t at = rest.rfind('@');
  if (at != std::string_view::npos) rest.remove_prefix(at + 1);
  if (rest.starts_with('[')) return Lower(rest.substr(0, rest.find(']') + 1));
  return Lower(rest.substr(0, rest.find(':')));
}

bool IsWebScheme(std::string_view scheme) { return scheme == "http" || scheme == "https" || scheme == "ws" || scheme == "wss" || scheme == "ftp"; }

// Whether fetching `address` asks the network for something, and whose host. `names_element`: it is a url() where "#id" means an element of the page.
bool Fetches(std::string_view address, CssLoadKind kind, bool names_element, std::string* host) {
  const std::string clean = CleanAddress(address);
  host->clear();
  // A browser looks for the "#" before it trims, so " #x" is an address. An empty one is the page's own address, and Blink can fetch it: it counts.
  if (names_element && address.starts_with('#')) return false;
  const std::string scheme = SchemeOf(clean);
  if (scheme == "data" || scheme == "blob" || scheme == "about") {
    // Not a fetch, except that an imported stylesheet can itself import from anywhere.
    if (kind != CssLoadKind::kImport) return false;
    *host = scheme + ":";
    return true;
  }
  std::string_view rest = clean;
  if (IsWebScheme(scheme)) {
    rest.remove_prefix(scheme.size() + 1);
    while (!rest.empty() && IsSlash(rest.front())) rest.remove_prefix(1);
    *host = AuthorityHost(rest);
  } else if (!scheme.empty()) {
    *host = scheme + ":";
  } else if (rest.size() >= 2 && IsSlash(rest[0]) && IsSlash(rest[1])) {
    while (!rest.empty() && IsSlash(rest.front())) rest.remove_prefix(1);
    *host = AuthorityHost(rest);
  }
  return true;
}

// Cuts at the end of a character.
std::string Cut(std::string_view text, size_t max_bytes) {
  if (text.size() <= max_bytes) return std::string(text);
  size_t end = max_bytes;
  while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) --end;
  return std::string(text.substr(0, end));
}

// Whether the text of a custom property is a web address with a host: "https://a.example/x" or "//a.example/x", not a bare "//" used as a mark.
bool IsWebAddress(std::string_view text) {
  const std::string clean = CleanAddress(text);
  const std::string scheme = SchemeOf(clean);
  if (scheme != "http" && scheme != "https" && !(clean.size() >= 2 && IsSlash(clean[0]) && IsSlash(clean[1]))) return false;
  std::string host;
  return Fetches(clean, CssLoadKind::kProperty, false, &host) && !host.empty() && host.find(' ') == std::string::npos;
}

// `property`: of the declaration the load is in, or empty.
void AddLoad(CssLoadKind kind, std::string_view address, std::string_view property, size_t line, BoostCssCheck* check, bool names_element = false) {
  std::string host = "?";  // kVariable: not known
  if (kind != CssLoadKind::kVariable && !Fetches(address, kind, names_element, &host)) return;
  if (check->loads.size() < kMaxBoostCssLoads) {
    check->loads.push_back({kind, Cut(address, kMaxBoostPathBytes), host, line, Cut(property, kMaxBoostPathBytes)});
  } else {
    ++check->more_loads;
  }
  if (check->hosts.size() < kMaxBoostCssLoads && std::find(check->hosts.begin(), check->hosts.end(), host) == check->hosts.end()) check->hosts.push_back(host);
}

// An open bracket, with what a string directly or indirectly inside it is.
struct CssFrame {
  char close = ')';
  bool loads_strings = false;  // inside image-set() or src(), and not inside type() or url() within it
};

// The properties and descriptors that take an image or another resource, without a "-webkit-" or "-moz-" before them.
bool TakesResource(std::string_view property) {
  static constexpr auto kProperties = std::to_array<std::string_view>(
      {"additive-symbols", "backdrop-filter", "background",       "background-image", "border-image",  "border-image-source", "box-reflect",
       "clip-path",        "content",         "cursor",           "fill",             "filter",        "initial-value",       "list-style",
       "list-style-image", "marker",          "marker-end",       "marker-mid",       "marker-start",  "mask",                "mask-border",
       "mask-border-source", "mask-box-image", "mask-box-image-source", "mask-image", "negative",      "offset",              "offset-path",
       "pad",              "prefix",          "result",           "shape-outside",    "src",           "stroke",              "suffix",
       "symbols"});
  return std::find(kProperties.begin(), kProperties.end(), property) != kProperties.end();
}

// Those of them where url(#id) is the element of the page with that id, and nothing is fetched, when the url() is the value itself and not inside a function
// such as -webkit-cross-fade() or image-set(), which fetch it. The mask properties are not here: they take an image.
bool NamesElements(std::string_view property) {
  static constexpr auto kProperties =
      std::to_array<std::string_view>({"clip-path", "fill", "filter", "marker", "marker-end", "marker-mid", "marker-start", "stroke"});
  return std::find(kProperties.begin(), kProperties.end(), property) != kProperties.end();
}

std::string PropertyName(std::string_view written) {
  if (written.starts_with("--")) return std::string(written);
  std::string name = Lower(written);
  for (const std::string_view prefix : {"-webkit-", "-moz-"}) {
    if (name.starts_with(prefix)) return name.substr(prefix.size());
  }
  return name;
}

// `any_string`: a string in a custom property is a load, whatever it says.
void ScanCss(std::string_view css, bool any_string, BoostCssCheck* check) {
  CssTokens tokens(css);
  std::vector<CssFrame> open;
  bool import_next = false;  // after @import: the next string or url() is what it imports
  bool url_next = false;     // after url( with a quoted address
  bool rule_start = true;    // at the top level, where an at-rule may begin
  bool in_namespace = false;
  // The declaration whose value is being read, so that it is known what the value is used for.
  bool decl_start = false;    // the next token may be a declaration's name
  std::string decl_name;      // the name just read there
  std::string property;       // of the value being read
  size_t property_depth = 0;  // this many brackets were open where it began; 0: not in a value
  for (CssToken token = tokens.Next(); token.type != CssType::kEnd; token = tokens.Next()) {
    if (token.type == CssType::kSpace) continue;
    const bool loads_strings = !open.empty() && open.back().loads_strings;
    const bool importing = std::exchange(import_next, false);
    const bool in_url = std::exchange(url_next, false);
    const bool at_rule_start = std::exchange(rule_start, false);
    const bool may_declare = std::exchange(decl_start, false);
    const std::string after_name = std::exchange(decl_name, std::string());
    const bool custom = property_depth > 0 && property.starts_with("--");
    const bool resource = property_depth > 0 && TakesResource(property);
    const bool element_property = property_depth > 0 && NamesElements(property);
    const std::string_view in_property = property_depth > 0 ? std::string_view(property) : std::string_view();
    const CssLoadKind url_kind = importing ? CssLoadKind::kImport : CssLoadKind::kUrl;
    switch (token.type) {
      case CssType::kAtKeyword: {
        const std::string name = Lower(token.text);
        if (name == "import") import_next = true;
        if (name == "namespace" && open.empty() && at_rule_start) in_namespace = true;
        break;
      }
      case CssType::kString:
        if (in_url || importing) {
          // The string is inside the url( that is itself directly in the value.
          if (!in_namespace) AddLoad(url_kind, token.text, in_property, token.line, check, element_property && open.size() == property_depth + 1);
        } else if (loads_strings) {
          AddLoad(CssLoadKind::kImageSet, token.text, in_property, token.line, check);
        } else if (custom && (any_string || IsWebAddress(token.text))) {
          AddLoad(CssLoadKind::kProperty, token.text, in_property, token.line, check);
        }
        break;
      case CssType::kUrl:
        if (!in_namespace) AddLoad(url_kind, token.text, in_property, token.line, check, element_property && open.size() == property_depth);
        break;
      case CssType::kFunction: {
        const std::string name = Lower(token.text);
        const bool image_set = name == "image-set" || name == "-webkit-image-set" || name == "src";
        if (name == "url") {
          url_next = true;
          import_next = importing;
        }
        // A value the text does not hold: a variable, the parent's value, or one of the stylesheet's own @function functions.
        // In a [vars] value (`any_string`) any of them may take its value from the page, however deep.
        if ((loads_strings || resource || (custom && any_string)) && (name == "var" || name == "env" || name == "attr" || name == "inherit" || name.starts_with("--"))) {
          AddLoad(CssLoadKind::kVariable, std::string_view(), in_property, token.line, check);
        }
        open.push_back({')', image_set || (loads_strings && name != "type" && name != "url")});
        break;
      }
      case CssType::kIdent:
        if (may_declare) decl_name = token.text;
        break;
      case CssType::kDelim:
        if (token.delim == '(' || token.delim == '[' || token.delim == '{') {
          if (token.delim == '{') {
            if (open.empty()) in_namespace = false;
            if (!custom && open.size() == property_depth) property_depth = 0;  // what looked like a declaration was a selector, as "a:hover {"
            if (property_depth == 0) decl_start = true;
          }
          open.push_back({token.delim == '(' ? ')' : token.delim == '[' ? ']' : '}', loads_strings});
        } else if (!open.empty() && token.delim == open.back().close) {
          open.pop_back();
          if (open.size() < property_depth) property_depth = 0;
          if (token.delim == '}') {
            if (property_depth == 0) decl_start = true;
            if (open.empty()) rule_start = true;
          }
        } else if (token.delim == ';') {
          if (open.size() == property_depth) property_depth = 0;
          if (property_depth == 0 && !open.empty() && open.back().close == '}') decl_start = true;
          if (open.empty()) {
            in_namespace = false;
            rule_start = true;
          }
        } else if (token.delim == ':' && !after_name.empty() && !open.empty()) {
          property = PropertyName(after_name);
          property_depth = open.size();
        }
        break;
      default:
        break;
    }
  }
}

// Whether a [vars] value stands on its own in "--boost-x: <value>;": nothing left open (a string, a comment, a bracket, a URL, an escape) and nothing that
// ends the declaration or the rule.
bool IsClosedCssValue(std::string_view value) {
  size_t backslashes = 0;
  while (backslashes < value.size() && value[value.size() - 1 - backslashes] == '\\') ++backslashes;
  if (backslashes % 2 == 1) return false;
  CssTokens tokens(value);
  std::string open;
  for (CssToken token = tokens.Next(); token.type != CssType::kEnd; token = tokens.Next()) {
    if (token.unclosed || token.type == CssType::kBadString || token.type == CssType::kBadUrl) return false;
    if (token.type == CssType::kFunction) open.push_back(')');
    if (token.type != CssType::kDelim) continue;
    const char c = token.delim;
    if (c == '{' || c == '}') return false;
    if (c == '(') open.push_back(')');
    if (c == '[') open.push_back(']');
    if (c == ')' || c == ']') {
      if (open.empty() || open.back() != c) return false;
      open.pop_back();
    }
    if (c == ';' && open.empty()) return false;
  }
  return open.empty() && !tokens.unclosed_comment();
}

// ---- Hosts ----

constexpr size_t kMaxHostBytes = 253;
constexpr size_t kMaxHostLabelBytes = 63;

// A number as a URL parser reads a host's last part: an IPv4 address then, or nothing.
bool IsNumberLabel(std::string_view label) {
  const bool hex = label.starts_with("0x");
  if (hex) label.remove_prefix(2);
  return (hex || !label.empty()) && label.find_first_not_of(hex ? "0123456789abcdef" : "0123456789") == std::string_view::npos;
}

// Four decimal numbers from 0 to 255 without leading zeros: the one spelling of an IPv4 address that a URL has.
bool IsDottedQuad(std::string_view host) {
  size_t parts = 0;
  while (true) {
    const size_t dot = host.find('.');
    const std::string_view part = host.substr(0, dot);
    if (part.empty() || part.size() > 3 || part.find_first_not_of("0123456789") != std::string_view::npos || (part.size() > 1 && part.front() == '0')) return false;
    int number = 0;
    for (const char c : part) number = number * 10 + (c - '0');
    if (number > 255) return false;
    ++parts;
    if (dot == std::string_view::npos) return parts == 4;
    host.remove_prefix(dot + 1);
  }
}

// One entry of `sites`, or a folder's name read as one. False with `problem`.
bool ReadHost(std::string_view written, BoostSuffixCheck is_public_suffix, BoostSite* site, std::string* problem) {
  const auto refuse = [&](const std::string& why) {
    *problem = Quoted(written) + " " + why;
    return false;
  };
  std::string host = Lower(written);
  if (host.find('/') != std::string::npos || host.find(':') != std::string::npos || host.find_first_of("?#@") != std::string::npos) {
    return refuse("is not a host: write it without https://, a port or a path, such as mail.google.com");
  }
  site->subdomains = host.starts_with("*.");
  if (site->subdomains) host.erase(0, 2);
  if (host.ends_with('.')) host.pop_back();
  if (host == "*" || (site->subdomains && host.empty())) return refuse("is every website: name a host, such as example.com or *.example.com");
  if (host.find('*') != std::string::npos) return refuse("is not a host: \"*\" is only written first, as in *.example.com");
  if (host.empty() || host.size() > kMaxHostBytes) return refuse("is not a host");
  size_t label = 0;
  for (size_t i = 0; i <= host.size(); ++i) {
    if (i == host.size() || host[i] == '.') {
      const size_t length = i - label;
      if (length == 0 || length > kMaxHostLabelBytes || host[label] == '-' || host[i - 1] == '-') return refuse("is not a host");
      label = i + 1;
    } else if (!(IsAlnum(host[i]) || host[i] == '-' || host[i] == '_')) {
      return refuse("is not a host: write a name with other letters as punycode (xn--...)");
    }
  }
  const std::string_view last = std::string_view(host).substr(host.rfind('.') + 1);  // the whole host when it has no dot
  if (IsNumberLabel(last)) {
    if (site->subdomains || !IsDottedQuad(host)) return refuse("is not a host");
  } else if (site->subdomains && host.find('.') == std::string::npos) {
    return refuse("is every site of a top-level domain: name a domain, such as *.example.com");
  } else if (site->subdomains && !is_public_suffix) {
    return refuse("is checked by the browser, which knows the public suffixes: a site with * before it is not accepted here");
  } else if (site->subdomains && is_public_suffix(host)) {
    return refuse("is every site under a public suffix: name one domain under it");
  }
  site->host = std::move(host);
  return true;
}

// ---- Path globs ----

// A part of the path that a URL never keeps: "." or "..".
bool HasDotSegment(std::string_view path) {
  path = path.substr(0, path.find('?'));
  while (!path.empty()) {
    path.remove_prefix(1);  // the "/"
    const std::string_view part = path.substr(0, path.find('/'));
    if (part == "." || part == "..") return true;
    path.remove_prefix(part.size());
  }
  return false;
}

// ---- Matching a glob to an address ----
// Chromium's match patterns are not used for the path or the query (they compare the unescaped text, fall back to the raw text, and let "*" run from the path into
// the query), so the core decides. An address is read as units: one character, or one whole "%XX". A character that a glob may hold matches a unit that is
// that character alone, and "*" matches any run of units.

// Stands for an escape that is not of an unreserved character. It is a control character, which a glob cannot have.
constexpr char kOtherUnit = '\x01';

bool IsUnreserved(char c) { return IsAlnum(c) || std::string_view("-._~").find(c) != std::string_view::npos; }

// What a glob may be made of: the characters that an address can write only one way, so that what is compared is what is written. Everything else
// ("%", "(", a quote, a space, a letter outside ASCII) is written in more than one way by addresses.
bool IsPlainGlobCharacter(char c) { return IsAlnum(c) || std::string_view("-._~/*?=&").find(c) != std::string_view::npos; }

// The byte that "%XX" at `at` stands for, or -1.
int EscapedByte(std::string_view text, size_t at) {
  if (at + 2 >= text.size() || text[at] != '%' || HexValue(text[at + 1]) < 0 || HexValue(text[at + 2]) < 0) return -1;
  return HexValue(text[at + 1]) * 16 + HexValue(text[at + 2]);
}

// The address as one character for each unit: "%41" is "A" and "%2E" is ".", in any case, as the escape of an unreserved character is the character. Every
// other escape is `kOtherUnit`. A character as it is written is itself: one that a glob cannot hold is matched by "*" only.
std::string UnitsOf(std::string_view address) {
  std::string out;
  out.reserve(address.size());
  for (size_t i = 0; i < address.size();) {
    const int byte = EscapedByte(address, i);
    if (byte >= 0) {
      out.push_back(IsUnreserved(static_cast<char>(byte)) ? static_cast<char>(byte) : kOtherUnit);
      i += 3;
    } else {
      out.push_back(address[i++]);
    }
  }
  return out;
}

// Where `piece` first is in `text`, or npos, in time that grows with the two together (the address is the page's to write).
size_t FindPiece(std::string_view text, std::string_view piece) {
  if (piece.empty()) return 0;
  std::vector<size_t> fail(piece.size(), 0);
  for (size_t i = 1, k = 0; i < piece.size(); ++i) {
    while (k > 0 && piece[i] != piece[k]) k = fail[k - 1];
    if (piece[i] == piece[k]) ++k;
    fail[i] = k;
  }
  for (size_t i = 0, k = 0; i < text.size(); ++i) {
    while (k > 0 && text[i] != piece[k]) k = fail[k - 1];
    if (text[i] == piece[k]) ++k;
    if (k == piece.size()) return i + 1 - k;
  }
  return std::string_view::npos;
}

// "*" matches any run, "/" included; everything else is itself.
bool Wildcard(std::string_view glob, std::string_view text) {
  size_t star = glob.find('*');
  if (star == std::string_view::npos) return glob == text;
  if (!text.starts_with(glob.substr(0, star))) return false;
  text.remove_prefix(star);
  glob.remove_prefix(star + 1);
  // Each piece between two stars is taken where it first is.
  for (star = glob.find('*'); star != std::string_view::npos; star = glob.find('*')) {
    const size_t at = FindPiece(text, glob.substr(0, star));
    if (at == std::string_view::npos) return false;
    text.remove_prefix(at + star);
    glob.remove_prefix(star + 1);
  }
  return text.ends_with(glob);
}

// A glob is a path part, and a query part after its first "?". The path part is matched to the path and the query part to the query, and "*" does not cross from
// one to the other. Without a "?" any query will do. A path part that ends "/*" also takes the path without it.
bool GlobMatches(std::string_view glob, std::string_view path, std::string_view query) {
  const size_t mark = glob.find('?');
  const std::string_view path_glob = glob.substr(0, mark);
  // The stem, "/a*" of "/a*/*", is matched as a glob too.
  const bool folder = path_glob.ends_with("/*") && Wildcard(path_glob.substr(0, path_glob.size() - 2), path);
  const bool path_fits = Wildcard(path_glob, path) || folder;
  return path_fits && (mark == std::string_view::npos || Wildcard(glob.substr(mark + 1), query));
}

// The whole of the character that begins `text`, which a person would see as one.
std::string_view FirstCharacter(std::string_view text) {
  size_t length = 1;
  while (length < text.size() && length < 4 && (static_cast<unsigned char>(text[length]) & 0xC0) == 0x80) ++length;
  return text.substr(0, length);
}

// One entry of `paths` or `exclude`. False with `problem`.
bool CheckGlob(std::string_view written, std::string* problem) {
  const auto refuse = [&](const std::string& why) {
    *problem = Quoted(written) + " " + why;
    return false;
  };
  if (!written.starts_with('/')) return refuse("must start with /, such as /mail/*");
  for (size_t i = 0; i < written.size(); ++i) {
    if (IsPlainGlobCharacter(written[i])) continue;
    return refuse("has " + Quoted(FirstCharacter(written.substr(i))) + ", which an address can write in more than one way: write * in its place");
  }
  if (HasDotSegment(written)) return refuse("has a \".\" or \"..\" part, which no address keeps");
  if (written.size() > kMaxBoostPathBytes) return refuse("is longer than " + std::to_string(kMaxBoostPathBytes) + " bytes");
  return true;
}

// ---- boost.toml ----

void Warn(BoostFile* file, std::string line) {
  if (file->warnings.size() < kMaxBoostWarnings) {
    file->warnings.push_back(std::move(line));
  } else {
    ++file->more_warnings;
  }
}

// Letters to change, add, drop or swap with a neighbour to make one of the other.
size_t EditDistance(std::string_view a, std::string_view b) {
  std::vector<size_t> two_back(b.size() + 1), back(b.size() + 1), row(b.size() + 1);
  for (size_t j = 0; j <= b.size(); ++j) back[j] = j;
  for (size_t i = 1; i <= a.size(); ++i) {
    row[0] = i;
    for (size_t j = 1; j <= b.size(); ++j) {
      row[j] = std::min({back[j] + 1, row[j - 1] + 1, back[j - 1] + (a[i - 1] == b[j - 1] ? 0u : 1u)});
      if (i > 1 && j > 1 && a[i - 1] == b[j - 2] && a[i - 2] == b[j - 1]) row[j] = std::min(row[j], two_back[j - 2] + 1);
    }
    two_back = back;
    back = row;
  }
  return back[b.size()];
}

// The key of `keys` that `written` was probably meant to be, or nothing.
template <size_t N>
std::string_view NearKey(std::string_view written, const std::array<std::string_view, N>& keys) {
  std::string_view near;
  if (written.size() > 32) return near;
  const std::string lower = Lower(written);
  size_t best = 3;
  for (const std::string_view key : keys) {
    const size_t allowed = key.size() >= 5 ? 2 : key.size() >= 3 ? 1 : 0;
    const size_t distance = EditDistance(lower, key);
    if (distance <= allowed && distance < best) {
      near = key;
      best = distance;
    }
  }
  return near;
}

constexpr std::array<std::string_view, 13> kBoostKeys = {"v",      "name",  "enabled",     "http",    "sites", "paths", "exclude",
                                                         "frames", "run_at", "world",      "permissions", "command", "vars"};
// The keys that say where and whether a boost runs: one written under a [table] would be lost without a word.
constexpr std::array<std::string_view, 4> kScopeKeys = {"sites", "paths", "exclude", "enabled"};

// A key that says where or whether the boost runs, written under a [table], is lost to the boost: TOML gives every key to the last header above it. So every
// table and list is looked through. `where` is what holds `value`. The names of [command.<name>] tables are names. A var that is one value is a var, unless it has
// the name of one of those keys, in any capitals: `enabled = false` under [vars] is meant to turn the boost off.
void FindMisplaced(const Value& value, const std::string& where, bool commands, bool vars, std::vector<std::string>* blockers) {
  if (value.IsArray()) {
    for (size_t i = 0; i < value.size(); ++i) FindMisplaced(value.item(i), where, commands, vars, blockers);
  }
  if (!value.IsTable()) return;
  for (size_t i = 0; i < value.size(); ++i) {
    const std::string& key = value.key(i);
    const Value& item = value.item(i);
    const bool name = commands && item.IsTable();
    const bool var = vars && !item.IsTable() && !item.IsArray() && std::find(kScopeKeys.begin(), kScopeKeys.end(), Lower(key)) == kScopeKeys.end();
    const std::string_view meant = name || var ? std::string_view() : NearKey(key, kScopeKeys);
    if (meant.empty()) {
      FindMisplaced(item, where + "." + ShownText(key), false, false, blockers);
    } else {
      blockers->push_back(where + ": " + Quoted(key) + " is under a [table]; write " + std::string(meant) +
                          " above the first [table]: the boost applies to no page");
    }
  }
}

// What a list that says where the boost runs came to.
struct ReadList {
  bool written = false;  // the key is there
  bool whole = true;     // every item was taken
};

// `sites`, `paths` or `exclude`: `take` reads one string item and says why not. At most `max` are taken.
template <typename Take>
ReadList ReadStrings(const Value& root, const char* key, size_t max, BoostFile* file, Take take) {
  ReadList list;
  const Value* value = root.Find(key);
  if (!value) return list;
  list.written = true;
  if (!value->IsArray()) {
    list.whole = false;
    Warn(file, std::string(key) + " must be a list, such as " + key + " = [\"...\"]");
    return list;
  }
  if (value->size() > max) {
    list.whole = false;
    Warn(file, std::string(key) + " has " + std::to_string(value->size()) + " entries; only the first " + std::to_string(max) + " are read");
  }
  for (size_t i = 0; i < value->size() && i < max; ++i) {
    std::string problem;
    if (!value->item(i).IsString()) {
      problem = "every entry must be text in quotes";
    } else if (take(value->item(i).string_value(), &problem)) {
      continue;
    }
    list.whole = false;
    Warn(file, std::string(key) + ": " + problem);
  }
  return list;
}

// True or false at `key`; `otherwise` when it is not written, and `wrong` (with a warning) when it is written as anything else.
bool ReadFlag(const Value& root, const char* key, bool otherwise, bool wrong, const char* consequence, BoostFile* file) {
  const Value* value = root.Find(key);
  if (!value) return otherwise;
  if (value->IsBool()) return value->bool_value();
  Warn(file, std::string(key) + " must be true or false, without quotes" + consequence);
  return wrong;
}

// The place of the word at `key` in `words` (the first is the default and the answer for anything else, with a warning).
template <size_t N>
size_t ReadWord(const Value& root, const char* key, const std::array<std::string_view, N>& words, const char* choices, BoostFile* file) {
  const Value* value = root.Find(key);
  if (!value) return 0;
  if (value->IsString()) {
    for (size_t i = 0; i < N; ++i) {
      if (words[i] == value->string_value()) return i;
    }
  }
  Warn(file, std::string(key) + " must be " + choices);
  return 0;
}

// A title, as commands.jsonc takes one; empty with `problem`.
std::string ReadTitle(const Value& value, const char* key, size_t max_bytes, std::string* problem) {
  if (!value.IsString()) {
    *problem = std::string(key) + " must be text in quotes";
    return std::string();
  }
  const std::string_view text = TrimTitleText(value.string_value());
  if (text.empty()) {
    *problem = std::string(key) + " is empty";
  } else if (text.size() > max_bytes) {
    *problem = std::string(key) + " is longer than " + std::to_string(max_bytes) + " bytes";
  } else if (HasControlCharacter(text)) {
    *problem = std::string(key) + " has a control or text-direction character";
  } else {
    return std::string(text);
  }
  return std::string();
}

void ReadPermissions(const Value& root, BoostFile* file) {
  const Value* value = root.Find("permissions");
  if (!value) return;
  if (!value->IsArray()) {
    Warn(file, "permissions must be a list, such as permissions = [\"tabs.open\"]");
    return;
  }
  for (size_t i = 0; i < value->size(); ++i) {
    if (!value->item(i).IsString()) {
      Warn(file, "permissions: every entry must be text in quotes");
      continue;
    }
    const std::string& name = value->item(i).string_value();
    if (std::find(std::begin(kBoostPermissions), std::end(kBoostPermissions), name) == std::end(kBoostPermissions)) {
      const bool mods_only = name.starts_with("history.") || name == "widgets" || name == "pages";
      Warn(file, "permissions: " + Quoted(name) + (mods_only ? " is only for mods, not for boosts" : " is not a permission a boost can have"));
      continue;
    }
    if (std::find(file->permissions.begin(), file->permissions.end(), name) == file->permissions.end()) file->permissions.push_back(name);
  }
}

void ReadCommands(const Value& root, Os os, BoostFile* file) {
  const Value* tables = root.Find("command");
  if (!tables) return;
  if (!tables->IsTable()) {
    Warn(file, "command must be tables, one [command.<name>] each");
    return;
  }
  for (size_t i = 0; i < tables->size(); ++i) {
    const std::string& name = tables->key(i);
    const Value& table = tables->item(i);
    const std::string where = "command " + ShownText(name) + ": ";
    if (!IsEntryId(name)) {
      Warn(file, where + "a name has a-z, 0-9, _ and - only, starts with a letter or a digit, and is at most " + std::to_string(kMaxEntryIdBytes) + " bytes");
      continue;
    }
    if (!table.IsTable()) {
      Warn(file, where + "must be a table, such as [command." + name + "]");
      continue;
    }
    if (file->commands.size() == kMaxBoostCommands) {
      Warn(file, "only the first " + std::to_string(kMaxBoostCommands) + " commands are read");
      break;
    }
    for (size_t j = 0; j < table.size(); ++j) {
      if (table.key(j) != "title" && table.key(j) != "key") Warn(file, where + "unknown key " + Quoted(table.key(j)) + "; use title and key");
    }
    BoostCommand command;
    command.name = name;
    const Value* title = table.Find("title");
    if (!title) {
      Warn(file, where + "needs a title");
      continue;
    }
    std::string problem;
    command.title = ReadTitle(*title, "title", kMaxCommandTitleBytes, &problem);
    if (command.title.empty()) {
      Warn(file, where + problem);
      continue;
    }
    if (const Value* key = table.Find("key")) {
      if (!key->IsString()) {
        Warn(file, where + "key must be text in quotes, such as \"Mod+Shift+M\"");
      } else {
        const ParsedChord parsed = ParseKeyChord(key->string_value(), os);
        if (!parsed.chord) {
          Warn(file, where + parsed.problem);
        } else if (const auto use = ReservedKeyUse(*parsed.chord, os)) {
          Warn(file, where + KeyChordText(*parsed.chord, os) + " " + std::string(*use) + ", so Crescent can't use it");
        } else if (std::any_of(file->commands.begin(), file->commands.end(), [&](const BoostCommand& other) { return other.key == parsed.chord; })) {
          Warn(file, where + "another command of this boost has the key " + KeyChordText(*parsed.chord, os));
        } else {
          command.key = parsed.chord;
        }
      }
    }
    file->commands.push_back(std::move(command));
  }
}

bool IsVarName(std::string_view name) {
  if (name.empty() || name.size() > kMaxBoostVarNameBytes || !IsAlpha(name.front())) return false;
  return std::all_of(name.begin(), name.end(), [](char c) { return IsAlnum(c) || c == '_' || c == '-'; });
}

void ReadVars(const Value& root, BoostFile* file) {
  const Value* table = root.Find("vars");
  if (!table) return;
  if (!table->IsTable()) {
    Warn(file, "vars must be a table, such as [vars]");
    return;
  }
  for (size_t i = 0; i < table->size(); ++i) {
    const std::string& name = table->key(i);
    const Value& value = table->item(i);
    const std::string where = "vars." + ShownText(name) + ": ";
    if (!IsVarName(name)) {
      Warn(file, where + "a name has letters, digits, _ and - only, starts with a letter, and is at most " + std::to_string(kMaxBoostVarNameBytes) + " bytes");
      continue;
    }
    if (file->vars.size() == kMaxBoostVars) {
      Warn(file, "only the first " + std::to_string(kMaxBoostVars) + " vars are read");
      break;
    }
    BoostVar var;
    var.name = name;
    if (value.IsString()) {
      var.value = value.string_value();
    } else if (value.IsBool()) {
      var.kind = BoostVarKind::kBool;
      var.value = value.bool_value() ? "true" : "false";
    } else if ((value.IsInteger() || value.IsFloat()) && Serialize(value, &var.value)) {
      var.kind = BoostVarKind::kNumber;
    } else {
      Warn(file, where + "must be text, a number, or true or false");
      continue;
    }
    if (var.value.size() > kMaxBoostVarValueBytes) {
      Warn(file, where + "is longer than " + std::to_string(kMaxBoostVarValueBytes) + " bytes");
    } else if (HasControlCharacter(var.value)) {
      Warn(file, where + "has a control character or a line break");
    } else if (!IsClosedCssValue(var.value)) {
      Warn(file, where + "is not one CSS value: close its quotes, brackets and comments, and write no ; { or }");
    } else {
      file->vars.push_back(std::move(var));
    }
  }
}

void ReadKeys(const Value& root, Os os, BoostSuffixCheck is_public_suffix, BoostFile* file) {
  // Lines that are listed however many others there are.
  std::vector<std::string> blockers;
  for (size_t i = 0; i < root.size(); ++i) {
    const std::string& key = root.key(i);
    if (std::find(kBoostKeys.begin(), kBoostKeys.end(), key) != kBoostKeys.end()) continue;
    const std::string_view meant = NearKey(key, kBoostKeys);
    blockers.push_back("unknown key " + Quoted(key) + (meant.empty() ? std::string() : " (did you mean \"" + std::string(meant) + "\"?)") +
                       ": the boost applies to no page");
  }
  for (size_t i = 0; i < root.size(); ++i) {
    const std::string& key = root.key(i);
    FindMisplaced(root.item(i), ShownText(key), key == "command", key == "vars", &blockers);
  }
  if (const Value* value = root.Find("v"); value && !(value->IsInteger() && value->integer_value() == 1)) Warn(file, "v must be 1");
  if (const Value* value = root.Find("name")) {
    std::string problem;
    std::string name = ReadTitle(*value, "name", kMaxBoostNameBytes, &problem);
    if (name.empty()) {
      Warn(file, problem);
    } else {
      file->name = std::move(name);
    }
  }
  file->enabled = ReadFlag(root, "enabled", true, false, "; the boost is off", file);
  file->http = ReadFlag(root, "http", false, false, "", file);

  std::vector<BoostSite> sites;
  const ReadList site_list = ReadStrings(root, "sites", kMaxBoostSites, file, [&](const std::string& text, std::string* problem) {
    BoostSite site;
    if (!ReadHost(TrimTitleText(text), is_public_suffix, &site, problem)) return false;
    if (std::find(sites.begin(), sites.end(), site) == sites.end()) sites.push_back(std::move(site));
    return true;
  });
  const auto keep = [](const std::string& glob, std::vector<std::string>* out) {
    if (std::find(out->begin(), out->end(), glob) == out->end()) out->push_back(glob);
  };
  const auto read_path = [&](const std::string& text, std::string* problem) {
    if (!CheckGlob(text, problem)) return false;
    keep(text, &file->paths);
    return true;
  };
  const auto read_exclude = [&](const std::string& text, std::string* problem) {
    if (!CheckGlob(text, problem)) return false;
    keep(text, &file->exclude);
    return true;
  };
  const ReadList path_list = ReadStrings(root, "paths", kMaxBoostPaths, file, read_path);
  const ReadList exclude_list = ReadStrings(root, "exclude", kMaxBoostPaths, file, read_exclude);

  if (!site_list.written) {
    BoostSite site;
    std::string problem;
    if (ReadHost(file->id, is_public_suffix, &site, &problem)) {
      sites.push_back(std::move(site));
    } else {
      Warn(file, "the folder's name is not a website, so write sites = [\"...\"]");
    }
  }
  // A mistake in where it runs never widens it: it applies to no page until it is put right.
  const auto is_empty_list = [&root](const char* key) {
    const Value* value = root.Find(key);
    return value && value->IsArray() && value->size() == 0;
  };
  if (is_empty_list("sites")) Warn(file, "sites is empty; leave sites out to use the folder's name");
  if (is_empty_list("paths")) Warn(file, "paths is empty; leave paths out for every page of the sites");
  const bool nothing_listed = (site_list.written && sites.empty()) || (path_list.written && file->paths.empty()) || !exclude_list.whole;

  file->all_frames = ReadWord(root, "frames", std::array<std::string_view, 2>{"top", "all"}, "\"top\" or \"all\"", file) == 1;
  constexpr std::array<BoostRunAt, 3> kRunAt = {BoostRunAt::kIdle, BoostRunAt::kStart, BoostRunAt::kEnd};
  file->run_at = kRunAt[ReadWord(root, "run_at", std::array<std::string_view, 3>{"idle", "start", "end"}, "\"start\", \"end\" or \"idle\"", file)];
  file->world = ReadWord(root, "world", std::array<std::string_view, 2>{"isolated", "main"}, "\"isolated\" or \"main\"", file) == 1 ? BoostWorld::kMain
                                                                                                                                      : BoostWorld::kIsolated;
  ReadPermissions(root, file);
  ReadCommands(root, os, file);
  ReadVars(root, file);
  if (const std::string css = BoostVarsCss(*file); !css.empty()) {
    // The page's own CSS reads a var too: "image-set(var(--boost-x))" loads a string that it holds.
    BoostCssCheck check;
    ScanCss(css, true, &check);
    file->var_loads = std::move(check.loads);
  }

  if (!nothing_listed && blockers.empty()) file->sites = std::move(sites);
  if (nothing_listed) blockers.push_back("the boost applies to no page until sites, paths and exclude can be read");
  // Room is made for these.
  const size_t room = kMaxBoostWarnings - std::min(blockers.size(), kMaxBoostWarnings);
  if (file->warnings.size() > room) {
    file->more_warnings += file->warnings.size() - room;
    file->warnings.resize(room);
  }
  for (std::string& line : blockers) Warn(file, std::move(line));
}

// ---- Patterns ----

std::string HostOfPattern(const BoostSite& site) { return (site.subdomains ? "*." : "") + site.host; }

// "https://<host><path>" for each site, and "http://" with `http`.
std::vector<std::string> HostPatterns(const BoostFile& file, std::string_view path) {
  std::vector<std::string> out;
  for (const BoostSite& site : file.sites) {
    for (const char* scheme : {"https://", "http://"}) {
      if (!file.http && std::string_view(scheme) == "http://") continue;
      out.push_back(scheme + HostOfPattern(site) + std::string(path));
    }
  }
  return out;
}

// A page's host as the sites are written: lower case, without a trailing dot.
std::string HostName(std::string_view host) {
  std::string name = Lower(host);
  if (name.ends_with('.')) name.pop_back();
  return name;
}

bool IsWebStore(std::string_view host, std::string_view path) {
  if (host == "chromewebstore.google.com") return true;
  // `path` is read in units, so "%57" is "W". The first part of the path, in any case.
  return host == "chrome.google.com" && Lower(path.substr(0, path.find('/', 1))) == "/webstore";
}

// ---- The Scripts switch ----

constexpr std::string_view kScriptsKeyVersion = "1";
constexpr std::array<std::string_view, 6> kScriptsKeyNames = {"sites", "paths", "exclude", "frames", "world", "permissions"};

// A list as one text, whatever order it was written in. No entry holds a line break.
std::string Sorted(std::vector<std::string> items) {
  std::sort(items.begin(), items.end());
  items.erase(std::unique(items.begin(), items.end()), items.end());
  std::string out;
  for (const std::string& item : items) out += item + "\n";
  return out;
}

std::array<std::string, 6> ScriptsKeyParts(const BoostFile& file) {
  return {Sha256Hex(Sorted(HostPatterns(file, ""))),  // the hosts with their schemes
          Sha256Hex(Sorted(file.paths)),
          Sha256Hex(Sorted(file.exclude)),
          Sha256Hex(file.all_frames ? "all" : "top"),
          Sha256Hex(file.world == BoostWorld::kMain ? "main" : "isolated"),
          Sha256Hex(Sorted(file.permissions))};
}

std::vector<std::string_view> Split(std::string_view text, char separator) {
  std::vector<std::string_view> out;
  while (true) {
    const size_t at = text.find(separator);
    out.push_back(text.substr(0, at));
    if (at == std::string_view::npos) return out;
    text.remove_prefix(at + 1);
  }
}

}  // namespace

// ---- Folders ----

bool IsBoostId(std::string_view id) {
  if (id.empty() || id.size() > kMaxBoostIdBytes || id.front() == '.' || id.front() == '-') return false;
  return std::all_of(id.begin(), id.end(), [](char c) { return (c >= 'a' && c <= 'z') || IsDigit(c) || c == '.' || c == '-'; });
}

BoostFolders SelectBoostFolders(std::vector<std::string> names, bool cut_short) {
  BoostFolders out;
  std::sort(names.begin(), names.end());
  size_t not_listed = 0;
  size_t over = 0;
  for (const std::string& name : names) {
    if (name.empty() || name.front() == '.') continue;
    if (!IsBoostId(name)) {
      if (out.skipped.size() < kMaxSkippedBoostFolders) {
        out.skipped.push_back({ShownText(name), "its name is not a boost's: 1 to " + std::to_string(kMaxBoostIdBytes) +
                                                    " of a-z, 0-9, . and -, starting with a letter or a digit"});
      } else {
        ++not_listed;
      }
    } else if (out.read.size() < kMaxSuperBoosts) {
      out.read.push_back(name);
    } else {
      ++over;
    }
  }
  if (not_listed > 0) out.skipped.push_back({std::string(), std::to_string(not_listed) + " more folders are skipped for their names"});
  if (over > 0) {
    out.skipped.push_back({std::string(), "only the first " + std::to_string(kMaxSuperBoosts) + " boosts by name are read; " + std::to_string(over) + " are not"});
  }
  if (cut_short) {
    out.skipped.push_back({std::string(), std::string(kSuperBoostsFolderName) + "/ has more than " + std::to_string(kMaxSuperBoostFolderEntries) +
                                              " entries; not all were looked at"});
  }
  return out;
}

// ---- One boost ----

BoostFile ReadBoostFile(std::string_view id, std::optional<std::string_view> text, Os os, BoostSuffixCheck is_public_suffix) {
  BoostFile file;
  file.id = std::string(id);
  file.name = file.id;
  Value root = Value::MakeTable();
  if (!IsBoostId(id)) {
    file.error = "the folder's name is not a boost's";
    return file;
  }
  if (text) {
    if (text->size() > kMaxBoostFileBytes) {
      file.error = "larger than 64 KiB";
      return file;
    }
    ParseOptions options;
    options.max_bytes = kMaxBoostFileBytes;
    ParseResult parsed = Parse(*text, options);
    if (!parsed.ok) {
      file.error = "line " + std::to_string(parsed.error.line) + ": " + parsed.error.message;
      return file;
    }
    root = std::move(parsed.value);
    if (const Value* v = root.Find("v"); v && v->IsInteger() && v->integer_value() > 1) {
      file.error = "needs a newer Crescent (v = " + std::to_string(v->integer_value()) + ")";
      return file;
    }
  }
  file.ok = true;
  ReadKeys(root, os, is_public_suffix, &file);
  return file;
}

std::string BoostVarsCss(const BoostFile& file) {
  if (file.vars.empty()) return std::string();
  std::string out = ":root {\n";
  for (const BoostVar& var : file.vars) out += "  --boost-" + var.name + ": " + var.value + ";\n";
  return out + "}\n";
}

// ---- What a stylesheet loads ----

BoostCssCheck CheckBoostCss(std::string_view css) {
  BoostCssCheck check;
  if (css.size() > kMaxBoostCssBytes) {
    check.problem = "larger than 256 KiB";
  } else if (!internal::ValidUtf8(css)) {
    check.problem = "not UTF-8 text";
  } else {
    ScanCss(css, false, &check);
  }
  return check;
}

std::string BoostLoadsText(const BoostCssCheck& check) {
  if (check.hosts.empty()) return std::string();
  constexpr size_t kNamed = 3;
  std::string out = "loads from ";
  for (size_t i = 0; i < check.hosts.size() && i < kNamed; ++i) {
    if (i > 0) out += i + 1 == check.hosts.size() ? " and " : ", ";
    if (check.hosts[i].empty()) {
      out += "the page's own site";
    } else if (check.hosts[i] == "?") {
      out += "an address made from a variable";
    } else {
      out += ShownText(check.hosts[i]);
    }
  }
  if (check.hosts.size() > kNamed) out += " and " + std::to_string(check.hosts.size() - kNamed) + " more";
  return out;
}

std::string BoostScriptProblem(std::string_view script) {
  if (script.size() > kMaxBoostScriptBytes) return "larger than 512 KiB";
  if (!internal::ValidUtf8(script)) return "not UTF-8 text";
  return std::string();
}

// ---- Which pages ----

std::vector<std::string> BoostMatchPatterns(const BoostFile& file) {
  if (!file.ok || !file.enabled) return {};
  return HostPatterns(file, "/*");
}

bool BoostPageInScope(const BoostFile& file, std::string_view host, std::string_view path, std::string_view query) {
  if (!file.ok || file.sites.empty()) return false;
  // An address too long to look through is in no boost's scope.
  if (path.size() > kMaxBoostAddressBytes || query.size() > kMaxBoostAddressBytes) return false;
  const std::string path_units = path.empty() ? std::string("/") : UnitsOf(path);
  if (IsWebStore(HostName(host), path_units)) return false;
  const std::string query_units = UnitsOf(query);
  const auto matches = [&](const std::string& glob) { return GlobMatches(glob, path_units, query_units); };
  if (std::any_of(file.exclude.begin(), file.exclude.end(), matches)) return false;
  return file.paths.empty() || std::any_of(file.paths.begin(), file.paths.end(), matches);
}

bool BoostPageRefused(std::string_view host, std::string_view path) {
  return IsWebStore(HostName(host), path.empty() ? std::string("/") : UnitsOf(path));
}

std::vector<std::string> BoostRefusedMatchPatterns() {
  std::vector<std::string> out;
  for (const char* scheme : {"https://", "http://"}) {
    out.push_back(std::string(scheme) + "chromewebstore.google.com/*");
    // "/webstore*" also takes "/webstore2": more refused, never less.
    out.push_back(std::string(scheme) + "chrome.google.com/webstore*");
  }
  return out;
}

bool BoostSitesMayBeRefused(const BoostFile& file) {
  return std::any_of(file.sites.begin(), file.sites.end(), [](const BoostSite& s) {
    for (const char* refused : {"chromewebstore.google.com", "chrome.google.com"}) {
      if (s.subdomains ? SiteMatches(s.host, refused) : s.host == refused) return true;
    }
    return false;
  });
}

bool BoostMatchesPage(const BoostFile& file, std::string_view scheme, std::string_view host, std::string_view path_and_query) {
  if (scheme != "https" && !(scheme == "http" && file.http)) return false;
  const std::string name = HostName(host);
  const size_t mark = path_and_query.find('?');
  const bool site = std::any_of(file.sites.begin(), file.sites.end(),
                                [&](const BoostSite& s) { return s.subdomains ? SiteMatches(s.host, name) : s.host == name; });
  const std::string_view query = mark == std::string_view::npos ? std::string_view() : path_and_query.substr(mark + 1);
  return site && BoostPageInScope(file, host, path_and_query.substr(0, mark), query);
}

// ---- Commands ----

std::string BoostCommandId(std::string_view boost_id, std::string_view name) { return "boost." + std::string(boost_id) + "." + std::string(name); }

std::optional<BoostCommandRef> ParseBoostCommandId(std::string_view command_id) {
  if (!command_id.starts_with("boost.")) return std::nullopt;
  command_id.remove_prefix(6);
  const size_t dot = command_id.rfind('.');
  if (dot == std::string_view::npos) return std::nullopt;
  const std::string_view boost_id = command_id.substr(0, dot);
  const std::string_view name = command_id.substr(dot + 1);
  if (!IsBoostId(boost_id) || !IsEntryId(name)) return std::nullopt;
  return BoostCommandRef{std::string(boost_id), std::string(name)};
}

// ---- The Scripts switch ----

std::string BoostScriptsKey(const BoostFile& file) {
  std::string out(kScriptsKeyVersion);
  for (const std::string& part : ScriptsKeyParts(file)) out += ":" + part;
  return out;
}

std::string BoostScriptsOffReason(std::string_view stored, const BoostFile& file) {
  if (stored == BoostScriptsKey(file)) return std::string();
  const std::vector<std::string_view> was = Split(stored, ':');
  const std::array<std::string, 6> now = ScriptsKeyParts(file);
  std::vector<std::string_view> changed;
  if (was.size() == now.size() + 1 && was[0] == kScriptsKeyVersion) {
    for (size_t i = 0; i < now.size(); ++i) {
      if (was[i + 1] != now[i]) changed.push_back(kScriptsKeyNames[i]);
    }
  }
  if (changed.empty()) return "Scripts is off again: what this boost may do has to be allowed once more";
  std::string out = "Scripts is off again: boost.toml changed ";
  for (size_t i = 0; i < changed.size(); ++i) {
    if (i > 0) out += i + 1 == changed.size() ? " and " : ", ";
    out += changed[i];
  }
  return out;
}

}  // namespace crescent::config
