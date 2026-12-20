// Copyright 2026 Crescent Authors. MIT License.
// links.toml: see links_map.h.
#include "native/core/config/links_map.h"

#include <cstdint>
#include <utility>

#include "native/core/config/case_fold.h"
#include "native/core/config/entry_id.h"

namespace crescent::config {

namespace {

bool IsAsciiSpace(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v'; }

// Trims the ASCII white space and the no-break space (U+00A0, C2 A0) at both ends.
std::string_view Trim(std::string_view text) {
  for (;;) {
    if (!text.empty() && IsAsciiSpace(text.front())) {
      text.remove_prefix(1);
    } else if (text.size() >= 2 && static_cast<uint8_t>(text[0]) == 0xC2 && static_cast<uint8_t>(text[1]) == 0xA0) {
      text.remove_prefix(2);
    } else {
      break;
    }
  }
  for (;;) {
    if (!text.empty() && IsAsciiSpace(text.back())) {
      text.remove_suffix(1);
    } else if (text.size() >= 2 && static_cast<uint8_t>(text[text.size() - 2]) == 0xC2 && static_cast<uint8_t>(text.back()) == 0xA0) {
      text.remove_suffix(2);
    } else {
      break;
    }
  }
  return text;
}

// One UTF-8 sequence at `pos`: its code point and length, or length 1 with the byte's own value (flagged invalid) for a byte that does not start a valid sequence.
struct Decoded {
  uint32_t code = 0;
  size_t length = 1;
  bool valid = false;
};
Decoded DecodeAt(std::string_view text, size_t pos) {
  const uint8_t b0 = static_cast<uint8_t>(text[pos]);
  Decoded out;
  out.code = b0;
  if (b0 < 0x80) {
    out.valid = true;
    return out;
  }
  size_t length = 0;
  uint32_t code = 0;
  uint32_t minimum = 0;
  if ((b0 & 0xE0) == 0xC0) {
    length = 2;
    code = b0 & 0x1F;
    minimum = 0x80;
  } else if ((b0 & 0xF0) == 0xE0) {
    length = 3;
    code = b0 & 0x0F;
    minimum = 0x800;
  } else if ((b0 & 0xF8) == 0xF0) {
    length = 4;
    code = b0 & 0x07;
    minimum = 0x10000;
  } else {
    return out;
  }
  if (pos + length > text.size()) return out;
  for (size_t i = 1; i < length; ++i) {
    const uint8_t b = static_cast<uint8_t>(text[pos + i]);
    if ((b & 0xC0) != 0x80) return out;
    code = (code << 6) | (b & 0x3F);
  }
  if (code < minimum || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF)) return out;
  out.code = code;
  out.length = length;
  out.valid = true;
  return out;
}

void Append(std::string* out, uint32_t code) {
  if (code < 0x80) {
    out->push_back(static_cast<char>(code));
  } else if (code < 0x800) {
    out->push_back(static_cast<char>(0xC0 | (code >> 6)));
    out->push_back(static_cast<char>(0x80 | (code & 0x3F)));
  } else if (code < 0x10000) {
    out->push_back(static_cast<char>(0xE0 | (code >> 12)));
    out->push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
    out->push_back(static_cast<char>(0x80 | (code & 0x3F)));
  } else {
    out->push_back(static_cast<char>(0xF0 | (code >> 18)));
    out->push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3F)));
    out->push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
    out->push_back(static_cast<char>(0x80 | (code & 0x3F)));
  }
}

// The small letter of a capital, for the scripts FoldName covers; every other code point stays.
uint32_t Fold(uint32_t c) {
  if (c < 0x80) return (c >= 'A' && c <= 'Z') ? c + 32 : c;
  if (c >= 0xC0 && c <= 0xDE) return c == 0xD7 ? c : c + 32;                                 // Latin-1
  if (c >= 0x100 && c <= 0x137) return (c % 2 == 0 && c != 0x130) ? c + 1 : c;                // Latin Extended-A: pairs, the capital first
  if (c >= 0x139 && c <= 0x148) return c % 2 == 1 ? c + 1 : c;                                // (these pairs have the capital on the odd one)
  if (c >= 0x14A && c <= 0x177) return c % 2 == 0 ? c + 1 : c;
  if (c == 0x178) return 0xFF;
  if (c >= 0x179 && c <= 0x17E) return c % 2 == 1 ? c + 1 : c;
  if (c >= 0x391 && c <= 0x3A9) return c == 0x3A2 ? c : c + 32;                               // Greek
  if (c == 0x3C2) return 0x3C3;                                                               // final sigma
  if (c >= 0x410 && c <= 0x42F) return c + 32;                                                // Cyrillic
  if (c >= 0x400 && c <= 0x40F) return c + 80;
  return c;
}

// A piece of what the person wrote, for a warning: control characters (C0, DEL, C1) and the bidirectional controls (U+202A to U+202E, U+2066 to U+2069, which could
// make a warning read in another order than it was written) become spaces, and a long text is cut (at the end of a character) with an ellipsis.
std::string Shown(std::string_view text) {
  constexpr size_t kLimit = 40;
  std::string out;
  size_t pos = 0;
  while (pos < text.size()) {
    const Decoded d = DecodeAt(text, pos);
    if (out.size() >= kLimit) {
      out += "…";
      break;
    }
    if (!d.valid) {
      out.push_back('?');
    } else if (d.code < 0x20 || (d.code >= 0x7F && d.code <= 0x9F) || (d.code >= 0x202A && d.code <= 0x202E) || (d.code >= 0x2066 && d.code <= 0x2069)) {
      out.push_back(' ');
    } else {
      out.append(text.substr(pos, d.length));
    }
    pos += d.length;
  }
  return out;
}

std::string Quoted(std::string_view text) { return "\"" + Shown(text) + "\""; }

class Warnings {
 public:
  void Add(std::string line) {
    if (lines_.size() < kMaxLinksWarnings) {
      lines_.push_back(std::move(line));
    } else {
      ++more_;
    }
  }
  std::vector<std::string> lines_;
  size_t more_ = 0;
};

std::string Route(size_t number, const std::string& problem) {
  return "route " + std::to_string(number) + ": " + problem;
}

std::optional<std::string> DefaultNormalize(LinkMatch match, std::string_view text) {
  std::string out = FoldName(text);
  if (out.empty()) return std::nullopt;
  if (match == LinkMatch::kSite && out.find_first_of(" \t\r\n") != std::string::npos) return std::nullopt;
  return out;
}

// A text key of an entry: none when the key is not there, a string when it is text; sets *wrong_type for any other value.
const std::string* TextKey(const Value& entry, const char* key, bool* wrong_type) {
  const Value* value = entry.Find(key);
  if (!value) return nullptr;
  if (!value->IsString()) {
    *wrong_type = true;
    return nullptr;
  }
  return &value->string_value();
}

}  // namespace

namespace {

std::string AsciiLower(std::string_view text) {
  std::string out(text);
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
  }
  return out;
}

// Whether Chromium reads `host` as an IPv4 address: its last label is a number (digits, or 0x and hex digits). An IPv6 host
// ends in ], which no subdomain of a site does.
bool IsIpHost(std::string_view host) {
  const size_t dot = host.rfind('.');
  std::string_view last = dot == std::string_view::npos ? host : host.substr(dot + 1);
  const bool hex = last.starts_with("0x");
  if (hex) last.remove_prefix(2);
  if (!hex && last.empty()) return false;
  return last.find_first_not_of(hex ? "0123456789abcdef" : "0123456789") == std::string_view::npos;
}

}  // namespace

bool SiteMatches(std::string_view site, std::string_view host) {
  if (host.ends_with('.')) host.remove_suffix(1);
  if (site.empty() || host.empty()) return false;
  const std::string name = AsciiLower(host);
  if (name == site) return true;
  if (IsIpHost(name) || IsIpHost(site)) return false;
  return name.size() > site.size() && name.ends_with(site) && name[name.size() - site.size() - 1] == '.';
}

std::string FoldText(std::string_view text) {
  std::string out;
  out.reserve(text.size());
  size_t pos = 0;
  while (pos < text.size()) {
    const Decoded d = DecodeAt(text, pos);
    if (d.valid) {
      Append(&out, SimpleCaseFold(d.code));
    } else {
      out.push_back(text[pos]);
    }
    pos += d.length;
  }
  return out;
}

bool ContainsMatches(std::string_view text, std::string_view address) {
  return !text.empty() && AsciiLower(address).find(text) != std::string::npos;
}

std::string FoldName(std::string_view name) {
  const std::string_view trimmed = Trim(name);
  std::string out;
  out.reserve(trimmed.size());
  size_t pos = 0;
  while (pos < trimmed.size()) {
    const Decoded d = DecodeAt(trimmed, pos);
    if (d.valid) {
      Append(&out, Fold(d.code));
    } else {
      out.push_back(trimmed[pos]);
    }
    pos += d.length;
  }
  return out;
}

bool SameName(std::string_view a, std::string_view b) {
  const std::string folded = FoldName(a);
  return !folded.empty() && folded == FoldName(b);
}

LinksResolved ResolveLinks(const Value& merged, const PatternNormalizer& normalizer) {
  LinksResolved result;
  Warnings warnings;
  const auto finish = [&]() {
    result.warnings = std::move(warnings.lines_);
    result.more_warnings = warnings.more_;
    return std::move(result);
  };
  if (!merged.IsTable()) return finish();

  for (size_t i = 0; i < merged.size(); ++i) {
    if (merged.key(i) != "route") {
      warnings.Add(Quoted(merged.key(i)) + " isn't a links.toml key; write each rule as a [[route]] table");
    }
  }
  const Value* list = merged.Find("route");
  if (!list) return finish();
  if (!list->IsArray()) {
    warnings.Add("route must be written as [[route]] tables, one for each rule");
    return finish();
  }

  const auto normalize = [&](LinkMatch match, std::string_view text) -> std::optional<std::string> {
    return normalizer ? normalizer(match, text) : DefaultNormalize(match, text);
  };

  for (size_t i = 0; i < list->size(); ++i) {
    const size_t number = i + 1;
    if (result.routes.size() >= kMaxFileRoutes) {
      warnings.Add("only the first " + std::to_string(kMaxFileRoutes) + " routes are used; the other " + std::to_string(list->size() - i) + " are ignored");
      break;
    }
    const Value& entry = list->item(i);
    if (!entry.IsTable()) {
      warnings.Add(Route(number, "isn't a table; write it as [[route]]"));
      continue;
    }
    // An unknown key: the whole entry is ignored (a misspelled "spaec" would otherwise send links nowhere without a word).
    bool unknown_key = false;
    for (size_t k = 0; k < entry.size(); ++k) {
      const std::string& key = entry.key(k);
      if (key != "site" && key != "contains" && key != "space" && key != "profile" && key != "id") {
        warnings.Add(Route(number, "unknown key " + Quoted(key) + "; use site, contains, space, profile and id"));
        unknown_key = true;
        break;
      }
    }
    if (unknown_key) continue;

    bool wrong_type = false;
    for (const char* key : {"site", "contains", "space", "profile", "id"}) {
      const Value* value = entry.Find(key);
      if (value && !value->IsString()) {
        warnings.Add(Route(number, std::string(key) + " must be text in quotes"));
        wrong_type = true;
        break;
      }
    }
    if (wrong_type) continue;
    bool unused = false;
    const std::string* site = TextKey(entry, "site", &unused);
    const std::string* contains = TextKey(entry, "contains", &unused);
    const std::string* space = TextKey(entry, "space", &unused);
    const std::string* profile = TextKey(entry, "profile", &unused);
    const std::string* id = TextKey(entry, "id", &unused);
    // The id is checked as written, never trimmed or folded: a wrong one ignores the route, so it is never changed into another id behind the person's back.
    if (id && !IsEntryId(*id)) {
      warnings.Add(Route(number, "id " + Quoted(*id) + " isn't an id; use lowercase letters, digits, - and _, starting with a letter or digit, at most " +
                                     std::to_string(kMaxEntryIdBytes) + " bytes"));
      continue;
    }

    if (site && contains) {
      warnings.Add(Route(number, "has both site and contains; use one of them"));
      continue;
    }
    if (!site && !contains) {
      warnings.Add(Route(number, "needs site or contains"));
      continue;
    }
    const LinkMatch match = site ? LinkMatch::kSite : LinkMatch::kContains;
    const char* match_key = site ? "site" : "contains";
    const std::string_view raw = Trim(site ? *site : *contains);
    if (raw.empty()) {
      warnings.Add(Route(number, std::string(match_key) + " is empty"));
      continue;
    }
    // `contains` is kept as written (trimmed and lowercased), so its own length is the limit, as in Settings. A `site` may be a whole pasted address of which only the
    // host is kept, so the normalizer's check of the host (and the size of the file) bound it, as in Settings.
    if (match == LinkMatch::kContains && raw.size() > kMaxFileRoutePatternBytes) {
      warnings.Add(Route(number, std::string(match_key) + " is longer than " + std::to_string(kMaxFileRoutePatternBytes) + " bytes"));
      continue;
    }
    std::optional<std::string> pattern = normalize(match, raw);
    if (!pattern || pattern->empty() || pattern->size() > kMaxFileRoutePatternBytes) {
      warnings.Add(Route(number, match == LinkMatch::kSite ? Quoted(raw) + " isn't a site; write a domain such as github.com"
                                                           : Quoted(raw) + " can't be used as text to look for"));
      continue;
    }
    if (!space) {
      warnings.Add(Route(number, "needs space (the name of a Space)"));
      continue;
    }
    const std::string_view space_name = Trim(*space);
    if (space_name.empty()) {
      warnings.Add(Route(number, "space is empty"));
      continue;
    }
    if (space_name.size() > kMaxFileNameBytes) {
      warnings.Add(Route(number, "space is longer than " + std::to_string(kMaxFileNameBytes) + " bytes"));
      continue;
    }
    std::string_view profile_name;
    if (profile) {
      profile_name = Trim(*profile);
      if (profile_name.empty()) {
        warnings.Add(Route(number, "profile is empty; leave it out to apply the rule to every Profile"));
        continue;
      }
      if (profile_name.size() > kMaxFileNameBytes) {
        warnings.Add(Route(number, "profile is longer than " + std::to_string(kMaxFileNameBytes) + " bytes"));
        continue;
      }
    }
    // The last check, so only a route that reads cleanly holds its id: a route ignored for another reason does not make a later route with the same id a duplicate.
    if (id) {
      size_t earlier = 0;
      for (const FileRoute& taken : result.routes) {
        if (taken.id == *id) earlier = taken.number;
      }
      if (earlier != 0) {
        warnings.Add(Route(number, "id " + Quoted(*id) + " is already used by route " + std::to_string(earlier)));
        continue;
      }
    }
    FileRoute route;
    route.number = number;
    if (id) route.id = *id;
    route.match = match;
    route.pattern = std::move(*pattern);
    route.space = std::string(space_name);
    route.profile = std::string(profile_name);
    result.routes.push_back(std::move(route));
  }
  return finish();
}

ProfileLinks ApplyToProfile(const std::vector<FileRoute>& routes, std::string_view profile_name, const std::vector<SpaceName>& spaces,
                            const std::vector<std::string>& all_profile_names) {
  ProfileLinks out;
  const auto warn = [&](std::string line) {
    if (out.warnings.size() < kMaxLinksWarnings) {
      out.warnings.push_back(std::move(line));
    } else {
      ++out.more_warnings;
    }
  };
  for (const FileRoute& route : routes) {
    if (!route.profile.empty() && !SameName(route.profile, profile_name)) {
      bool known = false;
      for (const std::string& name : all_profile_names) known = known || SameName(route.profile, name);
      if (!all_profile_names.empty() && !known) warn(Route(route.number, "no Profile is named " + Quoted(route.profile)));
      continue;
    }
    const SpaceName* space = nullptr;
    size_t same_name = 0;
    for (const SpaceName& candidate : spaces) {
      if (!SameName(route.space, candidate.name)) continue;
      if (!space) space = &candidate;
      ++same_name;
    }
    if (!space) {
      warn(Route(route.number, "this Profile has no Space named " + Quoted(route.space)));
      continue;
    }
    if (same_name > 1) {
      warn(Route(route.number, "this Profile has " + std::to_string(same_name) + " Spaces named " + Quoted(route.space) + "; the first is used"));
    }
    out.applied.push_back({route, space->id});
  }
  return out;
}

std::vector<std::string> UnmatchedProfileWarnings(const std::vector<FileRoute>& routes, const std::vector<std::string>& all_profile_names) {
  std::vector<std::string> out;
  if (all_profile_names.empty()) return out;
  for (const FileRoute& route : routes) {
    if (route.profile.empty()) continue;
    bool known = false;
    for (const std::string& name : all_profile_names) known = known || SameName(route.profile, name);
    if (!known) out.push_back(Route(route.number, "no Profile is named " + Quoted(route.profile)));
  }
  return out;
}

}  // namespace crescent::config
