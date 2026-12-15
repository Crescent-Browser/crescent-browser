// Copyright 2026 Crescent Authors. MIT License.
// commands.jsonc: see commands_map.h.
#include "native/core/config/commands_map.h"

#include <algorithm>
#include <cstdint>
#include <utility>

#include "native/core/config/links_map.h"  // FoldName

namespace crescent::config {

namespace {

bool IsAsciiSpace(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v'; }

std::string_view Trim(std::string_view text) {
  while (!text.empty() && IsAsciiSpace(text.front())) text.remove_prefix(1);
  while (!text.empty() && IsAsciiSpace(text.back())) text.remove_suffix(1);
  return text;
}

// The code point at `pos` and the bytes it takes. The text is valid UTF-8 (the parser checked it) but a caller may pass anything: a bad byte is its own code point.
uint32_t NextCodePoint(std::string_view text, size_t pos, size_t* length) {
  const unsigned char b0 = static_cast<unsigned char>(text[pos]);
  size_t n = 1;
  uint32_t cp = b0;
  if (b0 >= 0xF0 && b0 < 0xF8) {
    n = 4;
    cp = b0 & 0x07;
  } else if (b0 >= 0xE0) {
    n = b0 < 0xF0 ? 3 : 1;
    cp = b0 & 0x0F;
  } else if (b0 >= 0xC0) {
    n = 2;
    cp = b0 & 0x1F;
  }
  if (pos + n > text.size()) n = 1;
  if (n == 1) {
    *length = 1;
    return b0;
  }
  for (size_t i = 1; i < n; ++i) cp = (cp << 6) | (static_cast<unsigned char>(text[pos + i]) & 0x3F);
  *length = n;
  return cp;
}

// Control characters of every kind: C0 and DEL, C1 (U+0080 to U+009F, which includes NEL), the line and paragraph separators (U+2028, U+2029) and the
// bidirectional controls (U+200E, U+200F, U+202A to U+202E, U+2066 to U+2069), which could make a text read in another order than it was written.
bool IsControlLike(uint32_t cp) {
  return cp < 0x20 || (cp >= 0x7F && cp <= 0x9F) || cp == 0x200E || cp == 0x200F || cp == 0x2028 || cp == 0x2029 || (cp >= 0x202A && cp <= 0x202E) ||
         (cp >= 0x2066 && cp <= 0x2069);
}

// The spaces a person may put around a title besides ASCII's: no-break space, U+1680, U+2000 to U+200A, U+202F, U+205F and the ideographic space U+3000.
bool IsUnicodeSpace(uint32_t cp) {
  return cp == 0xA0 || cp == 0x1680 || (cp >= 0x2000 && cp <= 0x200A) || cp == 0x202F || cp == 0x205F || cp == 0x3000;
}

// Trims ASCII white space and the spaces above from both ends.
std::string_view TrimUnicode(std::string_view text) {
  for (;;) {
    size_t length = 0;
    if (!text.empty() && (IsAsciiSpace(text.front()) || (static_cast<unsigned char>(text.front()) >= 0xC2 && IsUnicodeSpace(NextCodePoint(text, 0, &length))))) {
      text.remove_prefix(IsAsciiSpace(text.front()) ? 1 : length);
      continue;
    }
    break;
  }
  for (;;) {
    if (text.empty()) break;
    if (IsAsciiSpace(text.back())) {
      text.remove_suffix(1);
      continue;
    }
    // Back to the start of the last character.
    size_t start = text.size() - 1;
    while (start > 0 && (static_cast<unsigned char>(text[start]) & 0xC0) == 0x80) --start;
    size_t length = 0;
    if (IsUnicodeSpace(NextCodePoint(text, start, &length)) && start + length == text.size()) {
      text.remove_suffix(length);
      continue;
    }
    break;
  }
  return text;
}

bool HasControlLike(std::string_view text) {
  for (size_t pos = 0; pos < text.size();) {
    size_t length = 1;
    if (IsControlLike(NextCodePoint(text, pos, &length))) return true;
    pos += length;
  }
  return false;
}

// A piece of what the person wrote, for a warning: control characters (C0, DEL, C1), the line separators and the bidirectional controls become spaces, and a long text
// is cut at the end of a character with an ellipsis.
std::string Shown(std::string_view text) {
  constexpr size_t kLimit = 40;
  std::string out;
  size_t pos = 0;
  while (pos < text.size()) {
    if (out.size() >= kLimit) {
      out += "…";
      break;
    }
    size_t length = 1;
    const uint32_t cp = NextCodePoint(text, pos, &length);
    if (IsControlLike(cp)) out.push_back(' ');
    else out.append(text.substr(pos, length));
    pos += length;
  }
  return out;
}

std::string Quoted(std::string_view text) { return "\"" + Shown(text) + "\""; }

class Warnings {
 public:
  void Add(std::string line) {
    if (lines_.size() < kMaxCommandsWarnings) {
      lines_.push_back(std::move(line));
    } else {
      ++more_;
    }
  }
  std::vector<std::string> lines_;
  size_t more_ = 0;
};

// "entry 3: ..." for the person's file, "shipped entry 3: ..." for the file Crescent ships: the number is the place in the file the entry was written in.
std::string Entry(const CommandOrigin& origin, const std::string& problem) {
  return std::string(origin.layer == CommandLayer::kShipped ? "shipped entry " : "entry ") + std::to_string(origin.number) + ": " + problem;
}

bool IsIdChar(char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'; }

// [a-z0-9_]+(\.[a-z0-9_]+)+
bool IsDottedId(std::string_view id) {
  size_t parts = 0, length = 0;
  for (char c : id) {
    if (c == '.') {
      if (length == 0) return false;
      ++parts;
      length = 0;
    } else if (IsIdChar(c)) {
      ++length;
    } else {
      return false;
    }
  }
  return length > 0 && parts >= 1;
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

// The URL's placeholders: false, with the reason, for anything but {query}, {url} and {host} in braces.
bool CheckPlaceholders(std::string_view url, bool* uses_query, bool* uses_page, std::string* problem) {
  size_t pos = 0;
  while (pos < url.size()) {
    const char c = url[pos];
    if (c == '}') {
      *problem = "url has a } with no { before it; placeholders are {query}, {url} and {host}";
      return false;
    }
    if (c != '{') {
      ++pos;
      continue;
    }
    const size_t close = url.find('}', pos + 1);
    if (close == std::string_view::npos) {
      *problem = "url has a { with no } after it; placeholders are {query}, {url} and {host}";
      return false;
    }
    const std::string_view name = url.substr(pos + 1, close - pos - 1);
    if (name == "query") {
      *uses_query = true;
    } else if (name == "url" || name == "host") {
      *uses_page = true;
    } else {
      *problem = "url has {" + Shown(name) + "}, which isn't a placeholder; use {query}, {url} or {host}";
      return false;
    }
    pos = close + 1;
  }
  return true;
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

const std::string* IdOf(const Value& entry) {
  const Value* id = entry.IsTable() ? entry.Find("id") : nullptr;
  return id && id->IsString() ? &id->string_value() : nullptr;
}

std::string_view IdPrefix(std::string_view id) { return id.substr(0, id.find('.')); }

std::optional<std::string> DefaultSite(std::string_view text) {
  std::string out = FoldName(text);
  if (out.empty() || out.find_first_of(" \t\r\n") != std::string::npos) return std::nullopt;
  return out;
}

bool IsAliasSeparator(std::string_view text, size_t pos) {
  if (IsAsciiSpace(text[pos])) return true;
  // U+3000, the space CJK input methods type: it ends a keyword in the bar as a space does.
  return static_cast<unsigned char>(text[pos]) == 0xE3 && pos + 2 < text.size() && static_cast<unsigned char>(text[pos + 1]) == 0x80 &&
         static_cast<unsigned char>(text[pos + 2]) == 0x80;
}

}  // namespace

CommandsOverlay OverlayCommandsChecked(const Value& defaults, const Value& user) {
  CommandsOverlay result;
  if (!defaults.IsTable() || !user.IsTable()) {
    result.merged = user;
    return result;
  }
  // Everything but the list merges as TOML's overlay does.
  result.merged = Merge(defaults, user);
  const Value* shipped = defaults.Find("commands");
  const Value* mine = user.Find("commands");
  if (!shipped && !mine) return result;
  const Value no_entries = Value::MakeArray();
  if (!mine) mine = &no_entries;                  // a file with no list still has the shipped entries to check
  if (!mine->IsArray()) return result;            // what the person wrote is not a list: ResolveCommands says so
  if (shipped && !shipped->IsArray()) return result;

  Value list = Value::MakeArray();
  std::vector<CommandOrigin> origins;
  // The shipped file: only "crescent." ids. Each layer is checked on its own, before the overlay, with its own numbers.
  std::vector<size_t> override_slot;  // for each shipped entry that may be overridden: its place in `list`, or npos once overridden
  std::vector<std::string> shipped_ids;
  const size_t shipped_count = shipped ? shipped->size() : 0;
  for (size_t k = 0; k < shipped_count; ++k) {
    const Value& entry = shipped->item(k);
    CommandOrigin origin{CommandLayer::kShipped, k + 1, std::string()};
    const std::string* id = IdOf(entry);
    if (id && IsDottedId(*id) && IdPrefix(*id) != "crescent") {
      origin.refusal = "id " + Quoted(*id) + " must start with \"crescent.\" in the file Crescent ships";
    } else if (id && IsDottedId(*id)) {
      shipped_ids.push_back(*id);
      override_slot.push_back(list.size());
    } else {
      shipped_ids.emplace_back();
      override_slot.push_back(std::string::npos);
    }
    list.Append(entry);
    origins.push_back(std::move(origin));
  }
  for (size_t i = 0; i < mine->size(); ++i) {
    const Value& entry = mine->item(i);
    CommandOrigin origin{CommandLayer::kUser, i + 1, std::string()};
    const std::string* id = IdOf(entry);
    if (id && IsDottedId(*id)) {
      const std::string_view prefix = IdPrefix(*id);
      if (prefix == "crescent") {
        // Only to change an entry the shipped file defines.
        bool merged_in = false;
        for (size_t k = 0; k < shipped_ids.size() && !merged_in; ++k) {
          if (shipped_ids[k] != *id || override_slot[k] == std::string::npos) continue;  // the second entry with the same id is a duplicate, not another replacement
          list.item(override_slot[k]) = Merge(list.item(override_slot[k]), entry);
          origins[override_slot[k]] = origin;
          override_slot[k] = std::string::npos;
          merged_in = true;
        }
        if (merged_in) continue;
        const bool defined = std::find(shipped_ids.begin(), shipped_ids.end(), *id) != shipped_ids.end();
        origin.refusal = defined ? "id " + Quoted(*id) + " is already used by an earlier entry of this file"
                                 : "id " + Quoted(*id) + " starts with \"crescent.\", which is only for changing an entry Crescent ships; start yours with \"user.\"";
      } else if (prefix != "user") {
        origin.refusal = "id " + Quoted(*id) + " must start with \"user.\", such as \"user.jira\"";
      }
    }
    list.Append(entry);
    origins.push_back(std::move(origin));
  }
  result.merged.Set("commands", std::move(list));
  result.origins = std::move(origins);
  return result;
}

Value OverlayCommands(const Value& defaults, const Value& user) { return OverlayCommandsChecked(defaults, user).merged; }

CommandsResolved ResolveCommands(const Value& merged, const SiteNormalizer& normalizer, const std::vector<CommandOrigin>* origins) {
  CommandsResolved result;
  Warnings warnings;
  const auto finish = [&]() {
    result.warnings = std::move(warnings.lines_);
    result.more_warnings = warnings.more_;
    return std::move(result);
  };
  if (!merged.IsTable()) return finish();

  for (size_t i = 0; i < merged.size(); ++i) {
    if (merged.key(i) != "commands") {
      warnings.Add(Quoted(merged.key(i)) + " isn't a commands.jsonc key; write the entries in a \"commands\" list");
    }
  }
  const Value* list = merged.Find("commands");
  if (!list) return finish();
  if (!list->IsArray()) {
    warnings.Add("\"commands\" must be a list: [ { ... }, { ... } ]");
    return finish();
  }

  const auto normalize_site = [&](std::string_view text) -> std::optional<std::string> { return normalizer ? normalizer(text) : DefaultSite(text); };

  // Where each item was written (OverlayCommandsChecked); without it, the place in this list, as the person's file.
  const bool placed = origins && origins->size() == list->size();
  for (size_t i = 0; i < list->size(); ++i) {
    const CommandOrigin origin = placed ? (*origins)[i] : CommandOrigin{CommandLayer::kUser, i + 1, std::string()};
    const size_t number = origin.number;
    const auto warn = [&](const std::string& problem) { warnings.Add(Entry(origin, problem)); };
    if (!origin.refusal.empty()) {
      warn(origin.refusal);
      continue;
    }
    if (result.entries.size() >= kMaxCommandEntries) {
      warnings.Add("only the first " + std::to_string(kMaxCommandEntries) + " entries are used; the other " + std::to_string(list->size() - i) + " are ignored");
      break;
    }
    const Value& entry = list->item(i);
    if (entry.IsNull()) {
      warn("is null; write an object { \"id\": ..., \"title\": ..., \"url\": ... } or remove it");
      continue;
    }
    if (!entry.IsTable()) {
      warn("isn't an object; write it as { \"id\": ..., \"title\": ..., \"url\": ... }");
      continue;
    }
    // An unknown key: the whole entry is ignored (a misspelled "alises" would otherwise lose the aliases without a word).
    bool unknown_key = false;
    for (size_t k = 0; k < entry.size(); ++k) {
      const std::string& key = entry.key(k);
      if (key != "id" && key != "title" && key != "url" && key != "aliases" && key != "sites") {
        warn("unknown key " + Quoted(key) + "; use id, title, url, aliases and sites");
        unknown_key = true;
        break;
      }
    }
    if (unknown_key) continue;

    bool wrong_type = false;
    for (const char* key : {"id", "title", "url"}) {
      const Value* value = entry.Find(key);
      if (value && !value->IsString()) {
        warn(std::string(key) + " must be text in quotes");
        wrong_type = true;
        break;
      }
    }
    if (wrong_type) continue;
    bool unused = false;
    const std::string* id = TextKey(entry, "id", &unused);
    const std::string* title = TextKey(entry, "title", &unused);
    const std::string* url = TextKey(entry, "url", &unused);

    // The id.
    if (!id) {
      warn("needs an id such as \"user.jira\"");
      continue;
    }
    if (id->size() > kMaxCommandIdBytes || !IsDottedId(*id)) {
      warn("id " + Quoted(*id) + " must be lowercase words joined by dots, such as \"user.jira\" (letters a-z, digits and _; at most " +
                                     std::to_string(kMaxCommandIdBytes) + " bytes)");
      continue;
    }
    bool duplicate = false;
    for (const CommandEntry& earlier : result.entries) {
      if (earlier.id == *id) {
        warn("id " + Quoted(*id) + " is already used by " + (earlier.shipped ? "shipped entry " : "entry ") + std::to_string(earlier.number));
        duplicate = true;
        break;
      }
    }
    if (duplicate) continue;

    // The title.
    if (!title) {
      warn("needs a title");
      continue;
    }
    const std::string_view trimmed_title = TrimUnicode(*title);
    if (trimmed_title.empty()) {
      warn("title is empty");
      continue;
    }
    if (trimmed_title.size() > kMaxCommandTitleBytes) {
      warn("title is longer than " + std::to_string(kMaxCommandTitleBytes) + " bytes");
      continue;
    }
    if (HasControlLike(trimmed_title)) {
      warn("title has a line break or another control character");
      continue;
    }

    // The URL.
    if (!url) {
      warn("needs a url");
      continue;
    }
    const std::string_view trimmed_url = Trim(*url);
    if (trimmed_url.empty()) {
      warn("url is empty");
      continue;
    }
    if (trimmed_url.size() > kMaxCommandUrlBytes) {
      warn("url is longer than " + std::to_string(kMaxCommandUrlBytes) + " bytes");
      continue;
    }
    bool has_blank = false;
    for (char c : trimmed_url) has_blank = has_blank || static_cast<unsigned char>(c) <= 0x20 || static_cast<unsigned char>(c) == 0x7F;
    if (has_blank) {
      warn("url has a space or a control character; write a space as %20");
      continue;
    }
    size_t scheme_length = 0;
    if (trimmed_url.size() >= 8 && EqualsIgnoreCaseAscii(trimmed_url.substr(0, 8), "https://")) scheme_length = 8;
    else if (trimmed_url.size() >= 7 && EqualsIgnoreCaseAscii(trimmed_url.substr(0, 7), "http://")) scheme_length = 7;
    if (scheme_length == 0) {
      warn("url must start with https:// or http://");
      continue;
    }
    bool uses_query = false, uses_page = false;
    std::string problem;
    if (!CheckPlaceholders(trimmed_url, &uses_query, &uses_page, &problem)) {
      warn(problem);
      continue;
    }
    const std::string_view after_scheme = trimmed_url.substr(scheme_length);
    const std::string_view authority = after_scheme.substr(0, after_scheme.find_first_of("/?#"));
    if (authority.empty()) {
      warn("url has no site after " + std::string(trimmed_url.substr(0, scheme_length)));
      continue;
    }
    if (authority.find_first_of("{}") != std::string_view::npos) {
      warn("a placeholder can't be part of the site name; write it after the first /");
      continue;
    }
    if (authority.find('@') != std::string_view::npos) {
      warn("url can't hold a user name or password");
      continue;
    }

    // The aliases.
    std::vector<std::string> aliases;
    bool aliases_ok = true;
    if (const Value* value = entry.Find("aliases")) {
      if (!value->IsArray()) {
        warn("aliases must be a list of words in quotes, such as [\"jira\"]");
        continue;
      }
      if (value->size() > kMaxCommandAliases) {
        warn("has " + std::to_string(value->size()) + " aliases; at most " + std::to_string(kMaxCommandAliases) + " are allowed");
        continue;
      }
      for (size_t a = 0; a < value->size() && aliases_ok; ++a) {
        const Value& alias = value->item(a);
        if (!alias.IsString()) {
          warn("aliases must be words in quotes");
          aliases_ok = false;
          break;
        }
        const std::string_view word = Trim(alias.string_value());
        if (word.empty()) {
          warn("an alias is empty");
          aliases_ok = false;
          break;
        }
        if (word.size() > kMaxCommandAliasBytes) {
          warn("an alias is longer than " + std::to_string(kMaxCommandAliasBytes) + " bytes");
          aliases_ok = false;
          break;
        }
        bool one_word = !HasControlLike(word);
        for (size_t p = 0; p < word.size() && one_word; ++p) one_word = !IsAliasSeparator(word, p);
        if (!one_word) {
          warn("alias " + Quoted(word) + " must be one word, with no spaces");
          aliases_ok = false;
          break;
        }
        if (word.front() == '@') {
          warn("alias " + Quoted(word) + " can't start with @: the command bar keeps those for its own scopes (@spaces, @actions, @tabs, ...); write it without the @");
          aliases_ok = false;
          break;
        }
        std::string folded = FoldName(word);
        if (std::find(aliases.begin(), aliases.end(), folded) == aliases.end()) aliases.push_back(std::move(folded));
      }
      if (!aliases_ok) continue;
    }
    if (uses_query && aliases.empty()) {
      warn("uses {query} but has no aliases; add one (\"aliases\": [\"gh\"]), then type it, a space and what to fill in");
      continue;
    }

    // The sites.
    std::vector<std::string> sites;
    bool sites_ok = true;
    if (const Value* value = entry.Find("sites")) {
      if (!value->IsArray()) {
        warn("sites must be a list of domains in quotes, such as [\"example.com\"]");
        continue;
      }
      if (value->size() == 0) {
        warn("sites is empty; leave it out to offer the entry on every page");
        continue;
      }
      if (value->size() > kMaxCommandSites) {
        warn("has " + std::to_string(value->size()) + " sites; at most " + std::to_string(kMaxCommandSites) + " are allowed");
        continue;
      }
      for (size_t s = 0; s < value->size() && sites_ok; ++s) {
        const Value& site = value->item(s);
        if (!site.IsString()) {
          warn("sites must be domains in quotes");
          sites_ok = false;
          break;
        }
        const std::string_view raw = Trim(site.string_value());
        std::optional<std::string> normalized;
        if (!raw.empty() && raw.size() <= kMaxCommandUrlBytes) normalized = normalize_site(raw);
        if (!normalized || normalized->empty()) {
          warn(Quoted(raw) + " isn't a site; write a domain such as example.com");
          sites_ok = false;
          break;
        }
        if (std::find(sites.begin(), sites.end(), *normalized) == sites.end()) sites.push_back(std::move(*normalized));
      }
      if (!sites_ok) continue;
    }

    CommandEntry out;
    out.number = number;
    out.shipped = origin.layer == CommandLayer::kShipped;
    out.id = *id;
    out.title = std::string(trimmed_title);
    out.url = std::string(trimmed_url);
    out.aliases = std::move(aliases);
    out.sites = std::move(sites);
    out.uses_query = uses_query;
    out.uses_page = uses_page;
    result.entries.push_back(std::move(out));
  }
  return finish();
}

std::string FillCommandUrl(std::string_view url_template, std::string_view query, std::string_view page_url, std::string_view host) {
  std::string out;
  size_t pos = 0;
  while (pos < url_template.size()) {
    const size_t open = url_template.find('{', pos);
    if (open == std::string_view::npos) break;
    const size_t close = url_template.find('}', open + 1);
    if (close == std::string_view::npos) break;
    const std::string_view name = url_template.substr(open + 1, close - open - 1);
    out.append(url_template.substr(pos, open - pos));
    if (name == "query") out.append(query);
    else if (name == "url") out.append(page_url);
    else if (name == "host") out.append(host);
    else out.append(url_template.substr(open, close - open + 1));  // not reached for a checked entry
    pos = close + 1;
  }
  out.append(url_template.substr(pos));
  return out;
}

}  // namespace crescent::config
