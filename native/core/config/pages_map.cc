// Copyright 2026 Crescent Authors. MIT License.
// Your own pages: the folders, page.toml, what a page needs and what a section is drawn from. See pages_map.h.
#include "native/core/config/pages_map.h"

#include <algorithm>
#include <array>
#include <set>
#include <span>
#include <utility>

#include "native/core/config/toml_lines.h"
#include "native/core/config/commands_map.h"  // ReadTitleKey, ShownText, TrimTitleText, HasControlCharacter
#include "native/core/config/durations.h"
#include "native/core/config/entry_id.h"
#include "native/core/config/hooks.h"  // HookNameSkipReason
#include "native/core/config/internal.h"  // ValidUtf8
#include "native/core/config/jsonc.h"
#include "native/core/config/pages_schedule.h"  // DaysFromCivil
#include "native/core/config/provider_rows.h"  // IsPlainWebAddress
#include "native/core/config/secrets.h"
#include "native/core/config/toml.h"

namespace crescent::config {

namespace {

bool IsLower(char c) { return c >= 'a' && c <= 'z'; }
bool IsDigit(char c) { return c >= '0' && c <= '9'; }

// 1 to `max` of a-z, 0-9 and the characters in `more`, starting with a letter or a digit.
bool IsName(std::string_view name, std::string_view more, size_t max) {
  if (name.empty() || name.size() > max || !(IsLower(name.front()) || IsDigit(name.front()))) return false;
  return std::ranges::all_of(name, [&](char c) { return IsLower(c) || IsDigit(c) || more.find(c) != std::string_view::npos; });
}

std::string Lower(std::string_view text) {
  std::string lower;
  for (const char c : text) lower += (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
  return lower;
}

}  // namespace

// ---- Folders ----

bool IsPageId(std::string_view id) {
  if (id.empty() || id.size() > kMaxPageIdBytes || id.front() == '-') return false;
  return std::ranges::all_of(id, [](char c) { return IsLower(c) || IsDigit(c) || c == '-'; });
}

bool IsPageModId(std::string_view id) {
  const size_t dot = id.find('.');
  return dot != std::string_view::npos && IsName(id.substr(0, dot), "-", 32) && IsName(id.substr(dot + 1), "-", 32);
}

bool IsPageRef(std::string_view ref) {
  if (ref.starts_with("mod:")) return IsPageModId(ref.substr(4));
  return IsPageId(ref);
}

PageFolders SelectPageFolders(std::vector<std::string> names, bool cut_short, std::vector<size_t> positions) {
  PageFolders folders;
  // Each name keeps the place it had in the listing: a name that is not an id is never shown, so a person is told which entry it is by that place.
  std::vector<std::pair<std::string, size_t>> listed;
  for (size_t i = 0; i < names.size(); ++i) listed.emplace_back(std::move(names[i]), i < positions.size() ? positions[i] : 0);
  std::ranges::sort(listed);
  if (positions.empty()) {
    for (size_t i = 0; i < listed.size(); ++i) listed[i].second = i + 1;
  }
  std::vector<std::pair<std::string, size_t>> candidates;
  size_t unlisted = 0;
  for (auto& [name, position] : listed) {
    if (!name.empty() && name.front() == '.') continue;
    if (IsPageId(name)) {
      candidates.emplace_back(std::move(name), position);
      continue;
    }
    if (folders.skipped.size() < kMaxSkippedPageFolders) {
      folders.skipped.push_back({std::string(), position, "a page's name is 1 to " + std::to_string(kMaxPageIdBytes) + " of a-z, 0-9 and -, not starting with -"});
    } else {
      ++unlisted;
    }
  }
  for (auto& [name, position] : candidates) {
    if (folders.read.size() < kMaxPages) {
      folders.read.push_back(std::move(name));
    } else {
      folders.unread.push_back(name);
      if (folders.skipped.size() < kMaxSkippedPageFolders) {
        folders.skipped.push_back({std::move(name), position, "at most " + std::to_string(kMaxPages) + " pages are read"});
      } else {
        ++unlisted;
      }
    }
  }
  if (unlisted > 0) folders.skipped.push_back({std::string(), 0, std::to_string(unlisted) + " more folders of pages/ are not read"});
  if (cut_short) {
    folders.skipped.push_back({std::string(), 0, "pages/ has more than " + std::to_string(kMaxPageFolderEntries) + " entries, so not all were looked at"});
  }
  return folders;
}

std::string PageFolderSkipLabel(const PageFolderSkip& skip) {
  if (!skip.name.empty()) return "pages/" + skip.name;
  if (skip.position == 0) return "pages/";
  return "entry " + std::to_string(skip.position) + " of pages/";
}

// ---- Kinds ----

const char* SectionKindName(SectionKind kind) {
  switch (kind) {
    case SectionKind::kUnwatched: return "unwatched";
    case SectionKind::kQuotes: return "quotes";
    case SectionKind::kCalendar: return "calendar";
    case SectionKind::kFeed: return "feed";
    case SectionKind::kScript: return "script";
    case SectionKind::kHtml: return "html";
    case SectionKind::kMod: return "mod";
  }
  return "";
}

std::optional<SectionKind> ParseSectionKind(std::string_view name) {
  for (const SectionKind kind : {SectionKind::kUnwatched, SectionKind::kQuotes, SectionKind::kCalendar, SectionKind::kFeed, SectionKind::kScript, SectionKind::kHtml,
                                 SectionKind::kMod}) {
    if (name == SectionKindName(kind)) return kind;
  }
  return std::nullopt;
}

const PageSection* PageFile::Find(std::string_view section_id) const {
  for (const PageSection& section : sections) {
    if (section.id == section_id) return &section;
  }
  return nullptr;
}

// ---- page.toml ----

namespace {

constexpr char kKindList[] = "unwatched, quotes, calendar, feed, script, html or mod";
constexpr char kPageKeys[] = "v, title, columns, refresh and [[section]]";

// A host name as a browser would take it for a site: ASCII letters, digits, "-" and "_" in parts with one dot between them, and a dot at the end if written. Another
// script is written in its xn-- form. A host that ends in a number (digits, or a hex number) is an IPv4 address to a browser, and an address is not a name: the
// network step decides what a name may point to, after it is resolved.
bool IsFetchHostName(std::string_view host) {
  if (host.ends_with('.')) host.remove_suffix(1);
  if (host.empty() || host.size() > 253) return false;
  std::string_view rest = host;
  std::string_view last;
  while (true) {
    const size_t dot = rest.find('.');
    const std::string_view label = rest.substr(0, dot);
    if (label.empty() || label.size() > 63 || label.front() == '-' || label.back() == '-') return false;
    for (const char c : label) {
      if (!IsDigit(c) && !IsLower(c) && !(c >= 'A' && c <= 'Z') && c != '-' && c != '_') return false;
    }
    last = label;
    if (dot == std::string_view::npos) break;
    rest.remove_prefix(dot + 1);
  }
  if (std::ranges::all_of(last, IsDigit)) return false;
  if (last.size() >= 2 && last[0] == '0' && (last[1] == 'x' || last[1] == 'X') && std::ranges::all_of(last.substr(2), [](char c) { return IsDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); })) {
    return false;
  }
  return true;
}

// A name of this computer or of a local network, which a page never fetches: a name of one label ("localhost", "router") and every name under a suffix that is kept for
// local use, with or without the dot at the end, in any capitals. A proxy is never asked for one either. (A host that ends in a number is refused above, which takes the
// 127.x.x.x addresses.) What another name resolves to is the fetcher's to check, after it resolves.
bool IsLocalName(std::string_view host) {
  if (host.ends_with('.')) host.remove_suffix(1);
  if (host.find('.') == std::string_view::npos) return true;
  const std::string lower = Lower(host);
  if (lower == "home.arpa") return true;
  for (const std::string_view suffix : {std::string_view(".localhost"), std::string_view(".local"), std::string_view(".internal"), std::string_view(".home.arpa"), std::string_view(".lan"),
                                        std::string_view(".localdomain")}) {
    if (lower.ends_with(suffix)) return true;
  }
  return false;
}

// `{secret:NAME}` as the whole text: the name, or none.
std::optional<std::string_view> WholeSecret(std::string_view text) {
  constexpr std::string_view kStart = "{secret:";
  if (!text.starts_with(kStart) || !text.ends_with('}')) return std::nullopt;
  const std::string_view name = text.substr(kStart.size(), text.size() - kStart.size() - 1);
  if (!IsSecretName(name)) return std::nullopt;
  return name;
}

// An address a section fetches: https, with a host that is a name and no user name or password. With `allow_secret` the whole text may be `{secret:NAME}` instead.
bool ReadAddress(const Value& value, std::string_view key, bool allow_secret, PageSection* section, std::string* problem) {
  const std::string name(key);
  if (!value.IsString()) {
    *problem = name + " must be an https address in quotes";
    return false;
  }
  const std::string_view text = TrimTitleText(value.string_value());
  if (text.empty()) {
    *problem = name + " is empty";
    return false;
  }
  if (allow_secret && text.find("{secret:") == 0) {
    const std::optional<std::string_view> secret = WholeSecret(text);
    if (!secret) {
      *problem = name + " takes {secret:NAME} only as the whole value, with a name of A-Z, 0-9 and _ that does not start with a digit";
      return false;
    }
    section->ics_secret = std::string(*secret);
    return true;
  }
  if (text.find_first_of("{}") != std::string_view::npos) {
    *problem = name + (allow_secret ? " takes no placeholder except {secret:NAME} as the whole value" : " takes no placeholder");
    return false;
  }
  if (text.size() >= 7 && Lower(text.substr(0, 7)) == "http://") {
    *problem = name + " must be an https address; http is not fetched";
    return false;
  }
  if (text.size() < 8 || Lower(text.substr(0, 8)) != "https://" || !IsPlainWebAddress(text, kMaxPageAddressBytes)) {
    *problem = name + " must be an https address with a host, a port up to 65535 if any, at most " + std::to_string(kMaxPageAddressBytes) +
               " bytes, and no space, user name or password";
    return false;
  }
  std::string_view authority = text.substr(8);
  authority = authority.substr(0, authority.find_first_of("/?#"));
  if (authority.starts_with('[')) {
    *problem = name + " must name the site, not an IP address";
    return false;
  }
  std::string_view host = authority.substr(0, authority.find(':'));
  if (!IsFetchHostName(host)) {
    *problem = name + "'s host must be a name in ASCII letters, digits, - and . (another script is written in its xn-- form) that does not end in a number";
    return false;
  }
  if (IsLocalName(host)) {
    *problem = name + "'s host is this computer's own name or a local network's (localhost, .local, a name with no dot), which is never fetched";
    return false;
  }
  if (host.ends_with('.')) host.remove_suffix(1);
  section->address = std::string(text);
  section->host = Lower(host);
  return true;
}

bool ReadRange(const Value& value, std::string_view key, int64_t min, int64_t max, int64_t* out, std::string* problem) {
  if (!value.IsInteger() || value.integer_value() < min || value.integer_value() > max) {
    *problem = std::string(key) + " must be a whole number from " + std::to_string(min) + " to " + std::to_string(max) + ", without quotes";
    return false;
  }
  *out = value.integer_value();
  return true;
}

bool ReadRefresh(const Value& value, std::string_view key, int64_t min, int64_t max, int64_t* seconds, std::string* problem) {
  const std::optional<int64_t> parsed = value.IsString() ? ParseDuration(value.string_value()) : std::nullopt;
  if (!parsed) {
    *problem = std::string(key) + " must be a length of time in quotes, such as \"30s\", \"5m\" or \"2h\" (s, m, h, d or w after a whole number)";
    return false;
  }
  if (*parsed < min || *parsed > max) {
    const auto text = [](int64_t s) { return s % 3600 == 0 ? std::to_string(s / 3600) + "h" : s % 60 == 0 ? std::to_string(s / 60) + "m" : std::to_string(s) + "s"; };
    *problem = std::string(key) + " must be from " + text(min) + " to " + text(max);
    return false;
  }
  *seconds = *parsed;
  return true;
}

// The name of a file in scripts/: one name, not a path. Whether it runs is the program rules' to say, at the time.
bool IsPageScriptName(std::string_view name, std::string* problem) {
  if (name.empty() || name.size() > kMaxScriptNameBytes || name.find_first_of("/\\") != std::string_view::npos || HasControlCharacter(name)) {
    *problem = "is not the name of a file in scripts/: one name of at most " + std::to_string(kMaxScriptNameBytes) + " bytes, with no / and no control character";
    return false;
  }
  if (std::string reason = HookNameSkipReason(name); !reason.empty()) {
    *problem = "names a file that is never run: " + reason;
    return false;
  }
  return true;
}

bool IsHtmlFileName(std::string_view name) {
  if (name.size() <= 5 || name.size() > kMaxHtmlFileNameBytes || name.front() == '.' || !name.ends_with(".html")) return false;
  return std::ranges::all_of(name, [](char c) { return IsLower(c) || (c >= 'A' && c <= 'Z') || IsDigit(c) || c == '.' || c == '-' || c == '_'; });
}

bool IsSymbol(std::string_view symbol) {
  if (symbol.empty() || symbol.size() > kMaxSymbolBytes) return false;
  return std::ranges::all_of(symbol, [](char c) { return IsLower(c) || (c >= 'A' && c <= 'Z') || IsDigit(c) || std::string_view(".^=_:-").find(c) != std::string_view::npos; });
}

using KeyList = std::span<const std::string_view>;
constexpr std::array<std::string_view, 3> kUnwatchedKeys = {"feed", "show", "refresh"};
constexpr std::array<std::string_view, 4> kQuotesKeys = {"symbols", "source", "refresh", kSecretsKey};
constexpr std::array<std::string_view, 3> kCalendarKeys = {"ics", "days", "refresh"};
constexpr std::array<std::string_view, 3> kFeedKeys = {"feed", "show", "refresh"};
constexpr std::array<std::string_view, 3> kScriptKeys = {"run", "every", kSecretsKey};
constexpr std::array<std::string_view, 1> kHtmlKeys = {"file"};
constexpr std::array<std::string_view, 1> kModKeys = {"mod"};

KeyList KindKeys(SectionKind kind) {
  switch (kind) {
    case SectionKind::kUnwatched: return kUnwatchedKeys;
    case SectionKind::kQuotes: return kQuotesKeys;
    case SectionKind::kCalendar: return kCalendarKeys;
    case SectionKind::kFeed: return kFeedKeys;
    case SectionKind::kScript: return kScriptKeys;
    case SectionKind::kHtml: return kHtmlKeys;
    case SectionKind::kMod: return kModKeys;
  }
  return {};
}

std::string KeysText(SectionKind kind) {
  std::string text = "id, kind, title";
  for (const std::string_view key : KindKeys(kind)) text += ", " + std::string(key);
  const size_t last = text.rfind(", ");
  return text.replace(last, 2, " and ");
}

// A key that must be there.
const Value* Needed(const Value& table, std::string_view key, std::string_view example, std::string* problem) {
  const Value* value = table.Find(key);
  if (value == nullptr) *problem = "needs " + std::string(key) + ": " + std::string(example);
  return value;
}

// Reads the keys of the kind that the section has. False, with `problem` set, when the section is not used.
bool ReadKindKeys(const Value& table, int64_t page_refresh, PageSection* section, std::string* problem) {
  const auto optional_refresh = [&] {
    section->refresh_seconds = page_refresh;
    const Value* refresh = table.Find("refresh");
    return refresh == nullptr || ReadRefresh(*refresh, "refresh", kMinPageRefreshSeconds, kMaxPageRefreshSeconds, &section->refresh_seconds, problem);
  };
  switch (section->kind) {
    case SectionKind::kUnwatched:
    case SectionKind::kFeed: {
      const Value* feed = Needed(table, "feed", "the feed's address, feed = \"https://example.com/feed.xml\"", problem);
      if (feed == nullptr || !ReadAddress(*feed, "feed", false, section, problem)) return false;
      const bool unwatched = section->kind == SectionKind::kUnwatched;
      if (const Value* show = table.Find("show"); show != nullptr && !ReadRange(*show, "show", 1, unwatched ? kMaxUnwatchedShow : kMaxFeedShow, &section->show, problem)) return false;
      return optional_refresh();
    }
    case SectionKind::kQuotes: {
      const Value* symbols = Needed(table, "symbols", "the symbols to show, symbols = [\"AAPL\", \"NVDA\"]", problem);
      if (symbols == nullptr) return false;
      if (!symbols->IsArray() || symbols->size() == 0 || symbols->size() > kMaxQuoteSymbols) {
        *problem = "symbols must be a list of 1 to " + std::to_string(kMaxQuoteSymbols) + " texts in quotes";
        return false;
      }
      for (size_t i = 0; i < symbols->size(); ++i) {
        const Value& symbol = symbols->item(i);
        if (!symbol.IsString() || !IsSymbol(symbol.string_value())) {
          // What was written is not repeated.
          *problem = "symbols has an item that is not a symbol: text of 1 to " + std::to_string(kMaxSymbolBytes) + " of A-Z, a-z, 0-9 and . ^ = _ : -";
          return false;
        }
        section->symbols.push_back(symbol.string_value());
      }
      const Value* source = Needed(table, "source", "where the rows come from, source = \"script:quotes\" or source = \"mod:alex.stocks\"", problem);
      if (source == nullptr) return false;
      const std::string text = source->IsString() ? source->string_value() : std::string();
      if (text.starts_with("script:")) {
        std::string why;
        if (!IsPageScriptName(std::string_view(text).substr(7), &why)) {
          *problem = "source " + why;
          return false;
        }
        section->source = SectionSource::kScript;
        section->source_name = text.substr(7);
      } else if (text.starts_with("mod:") && IsPageModId(std::string_view(text).substr(4))) {
        section->source = SectionSource::kMod;
        section->source_name = text.substr(4);
      } else {
        *problem = "source must be \"script:<name>\", a file in scripts/, or \"mod:<user>.<name>\"; there is no built-in source of quotes";
        return false;
      }
      if (const Value* secrets = table.Find(kSecretsKey)) {
        if (section->source != SectionSource::kScript) {
          *problem = "secrets is only for a source that is a script; a mod gets none";
          return false;
        }
        if (!ReadSecretNames(*secrets, &section->secrets, problem)) return false;
      }
      return optional_refresh();
    }
    case SectionKind::kCalendar: {
      const Value* ics = Needed(table, "ics", "the calendar's address, ics = \"{secret:CALENDAR_ICS}\" or an https address", problem);
      if (ics == nullptr || !ReadAddress(*ics, "ics", true, section, problem)) return false;
      if (const Value* days = table.Find("days"); days != nullptr && !ReadRange(*days, "days", 1, kMaxCalendarDays, &section->days, problem)) return false;
      return optional_refresh();
    }
    case SectionKind::kScript: {
      const Value* run = Needed(table, "run", "the file in scripts/ that prints the section, run = \"ci-status\"", problem);
      if (run == nullptr) return false;
      std::string why;
      if (!run->IsString() || !IsPageScriptName(run->string_value(), &why)) {
        *problem = "run " + (run->IsString() ? why : std::string("must be text in quotes: the name of a file in scripts/"));
        return false;
      }
      section->run = run->string_value();
      section->every_seconds = page_refresh;
      if (const Value* every = table.Find("every"); every != nullptr && !ReadRefresh(*every, "every", kMinScriptEverySeconds, kMaxScriptEverySeconds, &section->every_seconds, problem)) return false;
      const Value* secrets = table.Find(kSecretsKey);
      return secrets == nullptr || ReadSecretNames(*secrets, &section->secrets, problem);
    }
    case SectionKind::kHtml: {
      const Value* file = Needed(table, "file", "a file of this folder, file = \"note.html\"", problem);
      if (file == nullptr) return false;
      if (!file->IsString() || !IsHtmlFileName(file->string_value())) {
        *problem = "file must be the name of an .html file in this folder, up to " + std::to_string(kMaxHtmlFileNameBytes) + " bytes of A-Z, a-z, 0-9 and . - _, not starting with a dot";
        return false;
      }
      section->file = file->string_value();
      return true;
    }
    case SectionKind::kMod: {
      const Value* mod = Needed(table, "mod", "the mod that fills it, mod = \"alex.pomodoro\"", problem);
      if (mod == nullptr) return false;
      if (!mod->IsString() || !IsPageModId(mod->string_value())) {
        *problem = "mod must be a mod's id: <user>.<name>, each 1 to 32 of a-z, 0-9 and -";
        return false;
      }
      section->mod = mod->string_value();
      return true;
    }
  }
  return false;
}

// One [[section]] table. `problem` is set when it is not used.
bool ReadSection(const Value& table, int64_t page_refresh, PageSection* section, std::string* problem) {
  const Value* id = table.Find("id");
  if (id == nullptr) {
    *problem = "needs an id: id = \"news\"";
    return false;
  }
  if (!id->IsString() || !IsEntryId(id->string_value())) {
    *problem = "an id has a-z, 0-9, _ and - only, starts with a letter or a digit, and is at most " + std::to_string(kMaxEntryIdBytes) + " bytes";
    return false;
  }
  section->id = id->string_value();
  const Value* kind = table.Find("kind");
  if (kind == nullptr) {
    *problem = std::string("needs a kind: ") + kKindList;
    return false;
  }
  const std::optional<SectionKind> parsed = kind->IsString() ? ParseSectionKind(kind->string_value()) : std::nullopt;
  if (!parsed) {
    *problem = std::string("kind must be ") + kKindList;
    return false;
  }
  section->kind = *parsed;
  const KeyList allowed = KindKeys(section->kind);
  for (size_t i = 0; i < table.size(); ++i) {
    const std::string& key = table.key(i);
    if (key == "id" || key == "kind" || key == "title" || std::ranges::find(allowed, key) != allowed.end()) continue;
    *problem = std::string("an unknown key for a ") + SectionKindName(section->kind) + " section, which takes " + KeysText(section->kind);
    return false;
  }
  bool present = false;
  if (!ReadTitleKey(table, "title", kMaxPageTitleBytes, &section->title, &present, problem)) return false;
  return ReadKindKeys(table, page_refresh, section, problem);
}

}  // namespace

std::optional<std::string> PageFetchHost(std::string_view url) {
  PageSection section;
  std::string problem;
  if (!ReadAddress(Value::MakeString(std::string(url)), "the address", false, &section, &problem) || section.address != url) return std::nullopt;
  return section.host;
}

PageFile ReadPageFile(std::string_view id, std::optional<std::string_view> text) {
  PageFile file;
  file.id = std::string(id);
  file.title = std::string(id);
  if (!text) {
    file.error = std::string("the folder has no ") + kPageFileName;
    return file;
  }
  if (text->size() > kMaxPageFileBytes) {
    file.error = std::string(kPageFileName) + " is larger than 64 KiB";
    return file;
  }
  ParseOptions options;
  options.max_bytes = kMaxPageFileBytes;
  options.name_keys = false;  // no key the person wrote is named in a message
  const ParseResult parsed = Parse(*text, options);
  if (!parsed.ok) {
    file.error = parsed.error.message;
    file.error_line = parsed.error.line;
    file.error_column = parsed.error.column;
    return file;
  }
  const Value& root = parsed.value;
  if (const Value* version = root.Find("v"); version != nullptr && version->IsInteger() && version->integer_value() > 1) {
    file.error = std::string(kPageFileName) + " is for a later version of Crescent";
    return file;
  }
  file.ok = true;
  const auto warn = [&](std::string line) {
    if (file.warnings.size() < kMaxPageWarnings) {
      file.warnings.push_back(std::move(line));
    } else {
      ++file.more_warnings;
    }
  };
  // Where a key or a section is written, for the words of a warning (a best effort from the lines of the text).
  const std::vector<TomlTablePlace> places = ScanTomlLines(*text);
  const auto where = [&](std::string_view key) {
    const TomlKeyPlace* place = places.front().Find(key);
    return place == nullptr ? std::string() : PlaceText(place->line, place->column);
  };
  for (size_t i = 0; i < root.size(); ++i) {
    const std::string& key = root.key(i);
    if (key != "v" && key != "title" && key != "columns" && key != "refresh" && key != "section") {
      warn(std::string("an unknown key; a page takes ") + kPageKeys + where(key));
    }
  }
  if (const Value* version = root.Find("v"); version != nullptr && !(version->IsInteger() && version->integer_value() == 1)) warn("v must be 1" + where("v"));
  bool present = false;
  std::string problem;
  if (!ReadTitleKey(root, "title", kMaxPageTitleBytes, &file.title, &present, &problem)) {
    warn(problem + where("title"));
    file.title = std::string(id);
  } else if (!present) {
    file.title = std::string(id);
  }
  if (const Value* columns = root.Find("columns"); columns != nullptr && !ReadRange(*columns, "columns", kMinPageColumns, kMaxPageColumns, &file.columns, &problem)) {
    warn(problem + where("columns"));
    file.columns = kDefaultPageColumns;
  }
  if (const Value* refresh = root.Find("refresh");
      refresh != nullptr && !ReadRefresh(*refresh, "refresh", kMinPageRefreshSeconds, kMaxPageRefreshSeconds, &file.refresh_seconds, &problem)) {
    warn(problem + "; " + std::to_string(kDefaultPageRefreshSeconds / 60) + "m is used" + where("refresh"));
    file.refresh_seconds = kDefaultPageRefreshSeconds;
  }
  const Value* sections = root.Find("section");
  if (sections == nullptr) return file;
  if (!sections->IsArray()) {
    warn("section must be written [[section]], once for each section" + where("section"));
    return file;
  }
  std::set<std::string, std::less<>> seen;
  const bool scan_agrees = CountTomlTables(places, "section", true) == sections->size();
  for (size_t i = 0; i < sections->size(); ++i) {
    const Value& table = sections->item(i);
    std::string label = "section " + std::to_string(i + 1);
    // A place only when the scan and the parser saw the same sections (an escaped name is not decoded by the scan), and this section's keys are the ones that were scanned.
    const TomlTablePlace* header = scan_agrees ? FindTomlTable(places, "section", true, i) : nullptr;
    if (header != nullptr && table.IsTable()) {
      std::vector<std::string> keys;
      for (size_t k = 0; k < table.size(); ++k) keys.push_back(table.key(k));
      if (!TomlKeysAgree(*header, keys)) header = nullptr;
    }
    const std::string here = header == nullptr ? std::string() : PlaceText(header->line, header->column);
    // The label is the section's place in the file, never its id or anything else the person wrote.
    if (!table.IsTable()) {
      warn(label + ": must be a table, written [[section]]" + here);
      continue;
    }
    PageSection section;
    section.number = i + 1;
    if (!ReadSection(table, file.refresh_seconds, &section, &problem)) {
      warn(label + ": " + problem + here);
      continue;
    }
    if (seen.contains(section.id)) {
      warn(label + ": the id is used by a section above, and an id must be one only" + here);
      continue;
    }
    if (file.sections.size() >= kMaxPageSections) {
      warn(label + ": at most " + std::to_string(kMaxPageSections) + " sections are used; this one is ignored" + here);
      continue;
    }
    seen.insert(section.id);
    file.sections.push_back(std::move(section));
  }
  return file;
}

// ---- What a page needs ----

namespace {

void AddOnce(std::vector<std::string>* list, const std::string& value) {
  if (std::ranges::find(*list, value) == list->end()) list->push_back(value);
}

std::string JoinWithAnd(const std::vector<std::string>& parts) {
  std::string text;
  for (size_t i = 0; i < parts.size(); ++i) {
    if (i > 0) text += i + 1 == parts.size() ? " and " : ", ";
    text += parts[i];
  }
  return text;
}

}  // namespace

PageNeeds PageNeedsOf(const PageFile& file) {
  PageNeeds needs;
  for (const PageSection& section : file.sections) {
    switch (section.kind) {
      case SectionKind::kUnwatched:
        needs.history = true;
        AddOnce(&needs.hosts, section.host);
        break;
      case SectionKind::kFeed: AddOnce(&needs.hosts, section.host); break;
      case SectionKind::kCalendar:
        if (section.ics_secret.empty()) {
          AddOnce(&needs.hosts, section.host);
        } else {
          ++needs.secret_addresses;
        }
        break;
      case SectionKind::kQuotes:
        AddOnce(section.source == SectionSource::kScript ? &needs.scripts : &needs.mods, section.source_name);
        break;
      case SectionKind::kScript: AddOnce(&needs.scripts, section.run); break;
      case SectionKind::kHtml: AddOnce(&needs.html_files, section.file); break;
      case SectionKind::kMod: AddOnce(&needs.mods, section.mod); break;
    }
  }
  std::ranges::sort(needs.hosts);
  std::ranges::sort(needs.scripts);
  std::ranges::sort(needs.mods);
  std::ranges::sort(needs.html_files);
  return needs;
}

std::string PageNeedsText(const PageNeeds& needs) {
  std::vector<std::string> parts;
  std::vector<std::string> loads = needs.hosts;
  if (needs.secret_addresses == 1) loads.push_back("one calendar address");
  if (needs.secret_addresses > 1) loads.push_back(std::to_string(needs.secret_addresses) + " calendar addresses");
  if (!loads.empty()) parts.push_back("loads from " + JoinWithAnd(loads));
  if (needs.history) parts.push_back("compares feeds with your history on this computer");
  if (!needs.scripts.empty()) {
    std::vector<std::string> names;
    for (const std::string& script : needs.scripts) names.push_back("scripts/" + script);
    parts.push_back("runs " + JoinWithAnd(names));
  }
  if (!needs.mods.empty()) parts.push_back(std::string(needs.mods.size() == 1 ? "uses the mod " : "uses the mods ") + JoinWithAnd(needs.mods));
  std::string text;
  for (size_t i = 0; i < parts.size(); ++i) text += (i > 0 ? "; " : "") + parts[i];
  return text;
}

std::string PageNeedsSummary(const PageNeeds& needs) {
  const auto count = [](size_t n, const char* one, const char* many) { return std::to_string(n) + " " + (n == 1 ? one : many); };
  std::vector<std::string> parts;
  std::vector<std::string> loads;
  if (!needs.hosts.empty()) loads.push_back(count(needs.hosts.size(), "host", "hosts"));
  if (needs.secret_addresses == 1) loads.push_back("one calendar address");
  if (needs.secret_addresses > 1) loads.push_back(std::to_string(needs.secret_addresses) + " calendar addresses");
  if (!loads.empty()) parts.push_back("loads from " + JoinWithAnd(loads));
  if (needs.history) parts.push_back("compares feeds with your history on this computer");
  if (!needs.scripts.empty()) parts.push_back("runs " + count(needs.scripts.size(), "script", "scripts"));
  if (!needs.mods.empty()) parts.push_back("uses " + count(needs.mods.size(), "mod", "mods"));
  if (!needs.html_files.empty()) parts.push_back("shows " + count(needs.html_files.size(), "html file", "html files"));
  std::string text;
  for (size_t i = 0; i < parts.size(); ++i) text += (i > 0 ? "; " : "") + parts[i];
  return text;
}

std::string CheckHtmlSection(std::string_view bytes) {
  if (bytes.size() > kMaxPageHtmlBytes) return "is larger than 256 KiB";
  if (bytes.find('\0') != std::string_view::npos) return "has a NUL character";
  if (!internal::ValidUtf8(bytes)) return "is not UTF-8";
  // The frame runs no script and the policies of the two documents load nothing, but a <link> (a DNS prefetch, a preconnect) reaches the network under no policy, and
  // http-equiv can navigate or set rules of its own. Tag and attribute names have no other spelling than these letters in any case, so looking for them finds every one.
  const std::string lower = Lower(bytes);
  const auto has_element = [&lower](std::string_view tag) {
    for (size_t at = lower.find(tag); at != std::string::npos; at = lower.find(tag, at + 1)) {
      const size_t end = at + tag.size();
      const char next = end < lower.size() ? lower[end] : '>';
      if (next == '>' || next == '/' || next == ' ' || next == '\t' || next == '\n' || next == '\r' || next == '\f') return true;
    }
    return false;
  };
  if (has_element("<link")) return "has a <link> element, which could reach the network";
  if (has_element("<base")) return "has a <base> element, which a section may not have";
  if (lower.find("http-equiv") != std::string::npos) return "has an http-equiv attribute, which a section may not have";
  return std::string();
}

// ---- Section data ----

const char* DataLayoutName(DataLayout layout) {
  switch (layout) {
    case DataLayout::kList: return "list";
    case DataLayout::kTable: return "table";
    case DataLayout::kStat: return "stat";
    case DataLayout::kText: return "text";
    case DataLayout::kQuotes: return "quotes";
  }
  return "";
}

namespace {

// Reads a text of the data: UTF-8 with no control character, trimmed, at most `max` bytes. `empty_ok`: nothing is a text too. False, with `why` set, when it is not.
bool ReadPlain(const Value& value, size_t max, bool empty_ok, std::string* out, std::string* why) {
  if (!value.IsString()) {
    *why = "is not a string";
    return false;
  }
  const std::string& raw = value.string_value();
  if (!internal::ValidUtf8(raw)) {
    *why = "is not UTF-8";
    return false;
  }
  if (HasControlCharacter(raw)) {
    *why = "has a control character or a line break";
    return false;
  }
  const std::string_view text = TrimTitleText(raw);
  if (text.size() > max) {
    *why = "is longer than " + std::to_string(max) + " bytes";
    return false;
  }
  if (text.empty() && !empty_ok) {
    *why = "is empty";
    return false;
  }
  *out = std::string(text);
  return true;
}

int DaysInMonth(int64_t year, int month) {
  static constexpr std::array<int, 12> kDays = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
  return month == 2 && leap ? 29 : kDays[static_cast<size_t>(month - 1)];
}

// 2026-12-13T08:00:00Z, with an optional fraction of a second and, in place of Z, an offset such as +08:00. Seconds since 1970-01-01 UTC, or none.
std::optional<int64_t> ParseIsoTime(std::string_view text) {
  const auto digits = [&](size_t at, size_t count) -> std::optional<int64_t> {
    if (at + count > text.size()) return std::nullopt;
    int64_t number = 0;
    for (size_t i = 0; i < count; ++i) {
      if (!IsDigit(text[at + i])) return std::nullopt;
      number = number * 10 + (text[at + i] - '0');
    }
    return number;
  };
  const auto is = [&](size_t at, char c) { return at < text.size() && text[at] == c; };
  const std::optional<int64_t> year = digits(0, 4);
  const std::optional<int64_t> month = digits(5, 2);
  const std::optional<int64_t> day = digits(8, 2);
  const std::optional<int64_t> hour = digits(11, 2);
  const std::optional<int64_t> minute = digits(14, 2);
  const std::optional<int64_t> second = digits(17, 2);
  if (!year || !month || !day || !hour || !minute || !second || !is(4, '-') || !is(7, '-') || !is(10, 'T') || !is(13, ':') || !is(16, ':')) return std::nullopt;
  if (*year < 1970 || *month < 1 || *month > 12 || *day < 1 || *day > DaysInMonth(*year, static_cast<int>(*month)) || *hour > 23 || *minute > 59 || *second > 59) return std::nullopt;
  size_t at = 19;
  if (is(at, '.')) {
    size_t fraction = at + 1;
    while (fraction < text.size() && IsDigit(text[fraction])) ++fraction;
    if (fraction == at + 1 || fraction - at - 1 > 9) return std::nullopt;
    at = fraction;
  }
  int64_t offset = 0;
  if (is(at, 'Z') && at + 1 == text.size()) {
    offset = 0;
  } else if ((is(at, '+') || is(at, '-')) && at + 6 == text.size() && is(at + 3, ':')) {
    const std::optional<int64_t> offset_hour = digits(at + 1, 2);
    const std::optional<int64_t> offset_minute = digits(at + 4, 2);
    if (!offset_hour || !offset_minute || *offset_hour > 23 || *offset_minute > 59) return std::nullopt;
    offset = (*offset_hour * 60 + *offset_minute) * 60 * (text[at] == '-' ? -1 : 1);
  } else {
    return std::nullopt;
  }
  const int64_t seconds = DaysFromCivil(*year, static_cast<int>(*month), static_cast<int>(*day)) * 86400 + *hour * 3600 + *minute * 60 + *second - offset;
  return seconds < 0 ? std::nullopt : std::optional<int64_t>(seconds);
}

class DataWarner {
 public:
  DataWarner(SectionData* data, std::string_view member) : data_(data), member_(member) {}
  // One item, row or stat is left out, for this reason.
  void Drop(size_t index, const std::string& why) {
    ++data_->dropped;
    if (data_->warnings.size() < kMaxDataWarnings) data_->warnings.push_back(std::string(member_) + "[" + std::to_string(index) + "]: " + why);
  }

 private:
  SectionData* data_;
  std::string_view member_;
};

// An optional text member of an item. False (the item is dropped) when it is there and wrong.
bool OptionalPlain(const Value& table, std::string_view key, size_t max, std::string* out, std::string* why) {
  const Value* value = table.Find(key);
  if (value == nullptr) return true;
  std::string problem;
  if (!ReadPlain(*value, max, true, out, &problem)) {
    *why = std::string(key) + " " + problem;
    return false;
  }
  return true;
}

bool ReadListItem(const Value& item, DataItem* out, std::string* why) {
  if (!item.IsTable()) {
    *why = "is not an object";
    return false;
  }
  const Value* title = item.Find("title");
  if (title == nullptr) {
    *why = "has no title";
    return false;
  }
  std::string problem;
  if (!ReadPlain(*title, kMaxDataTextBytes, false, &out->title, &problem)) {
    *why = "title " + problem;
    return false;
  }
  if (!OptionalPlain(item, "subtitle", kMaxDataTextBytes, &out->subtitle, why) || !OptionalPlain(item, "badge", kMaxDataBadgeBytes, &out->badge, why)) return false;
  if (const Value* url = item.Find("url")) {
    if (!url->IsString() || (!url->string_value().empty() && !IsPlainWebAddress(url->string_value(), kMaxPageAddressBytes))) {
      *why = "url is not an http or https address with a host";
      return false;
    }
    out->url = url->string_value();
  }
  if (const Value* tone = item.Find("tone")) {
    const std::string text = tone->IsString() ? tone->string_value() : std::string();
    if (text == "normal") {
      out->tone = DataTone::kNormal;
    } else if (text == "accent") {
      out->tone = DataTone::kAccent;
    } else if (text == "warn") {
      out->tone = DataTone::kWarn;
    } else {
      *why = "tone is not normal, accent or warn";
      return false;
    }
  }
  return true;
}

bool ReadStat(const Value& item, DataStat* out, std::string* why) {
  if (!item.IsTable()) {
    *why = "is not an object";
    return false;
  }
  const auto need = [&](std::string_view key, std::string* target) {
    const Value* value = item.Find(key);
    if (value == nullptr) {
      *why = "has no " + std::string(key);
      return false;
    }
    std::string problem;
    if (!ReadPlain(*value, kMaxDataTextBytes, false, target, &problem)) {
      *why = std::string(key) + " " + problem;
      return false;
    }
    return true;
  };
  if (!need("label", &out->label) || !need("value", &out->value)) return false;
  return OptionalPlain(item, "delta", kMaxDataDeltaBytes, &out->delta, why);
}

bool ReadQuote(const Value& item, DataQuote* out, std::string* why) {
  if (!item.IsTable()) {
    *why = "is not an object";
    return false;
  }
  const Value* symbol = item.Find("symbol");
  if (symbol == nullptr) {
    *why = "has no symbol";
    return false;
  }
  if (!symbol->IsString() || !IsSymbol(symbol->string_value())) {
    *why = "symbol is not a symbol: text of 1 to " + std::to_string(kMaxSymbolBytes) + " of A-Z, a-z, 0-9 and . ^ = _ : -";
    return false;
  }
  out->symbol = symbol->string_value();
  const Value* price = item.Find("price");
  if (price == nullptr) {
    *why = "has no price";
    return false;
  }
  std::string problem;
  if (!ReadPlain(*price, kMaxQuotePriceBytes, false, &out->price, &problem)) {
    *why = "price " + problem;
    return false;
  }
  if (std::ranges::none_of(out->price, IsDigit)) {
    *why = "price is text with a number in it, such as \"189.42\"";
    return false;
  }
  return OptionalPlain(item, "change", kMaxQuoteChangeBytes, &out->change, why);
}

bool ReadTable(const Value& root, SectionData* data) {
  const Value* columns = root.Find("columns");
  const Value* rows = root.Find("rows");
  if (columns == nullptr || rows == nullptr) {
    data->problem = "a table has \"columns\" and \"rows\"";
    return false;
  }
  if (!columns->IsArray() || columns->size() == 0 || columns->size() > kMaxTableColumns) {
    data->problem = "\"columns\" is a list of 1 to " + std::to_string(kMaxTableColumns) + " headings";
    return false;
  }
  for (size_t i = 0; i < columns->size(); ++i) {
    std::string heading;
    std::string why;
    if (!ReadPlain(columns->item(i), kMaxTableHeadingBytes, false, &heading, &why)) {
      data->problem = "heading " + std::to_string(i + 1) + " " + why;
      return false;
    }
    data->columns.push_back(std::move(heading));
  }
  if (!rows->IsArray()) {
    data->problem = "\"rows\" is a list of rows";
    return false;
  }
  DataWarner warner(data, "rows");
  for (size_t i = 0; i < rows->size(); ++i) {
    if (data->rows.size() >= kMaxTableLayoutRows) {
      data->ignored = rows->size() - i;
      break;
    }
    const Value& row = rows->item(i);
    if (!row.IsArray() || row.size() != data->columns.size()) {
      warner.Drop(i, "is not a list of " + std::to_string(data->columns.size()) + " texts, one for each column");
      continue;
    }
    std::vector<std::string> cells;
    std::string why;
    for (size_t cell = 0; cell < row.size(); ++cell) {
      std::string text;
      std::string problem;
      if (!ReadPlain(row.item(cell), kMaxDataTextBytes, true, &text, &problem)) {
        why = "cell " + std::to_string(cell + 1) + " " + problem;
        break;
      }
      cells.push_back(std::move(text));
    }
    if (!why.empty()) {
      warner.Drop(i, why);
      continue;
    }
    data->rows.push_back(std::move(cells));
  }
  return true;
}

}  // namespace

std::optional<int64_t> ParsePageTime(std::string_view text) { return ParseIsoTime(text); }

bool LayoutFitsSection(SectionKind kind, DataLayout layout) {
  switch (kind) {
    case SectionKind::kQuotes: return layout == DataLayout::kQuotes;
    case SectionKind::kScript:
    case SectionKind::kMod: return true;
    case SectionKind::kUnwatched:
    case SectionKind::kCalendar:
    case SectionKind::kFeed:
    case SectionKind::kHtml: return false;
  }
  return false;
}

std::vector<QuoteRow> QuoteRowsFor(const PageSection& section, const SectionData& data) {
  std::vector<QuoteRow> rows;
  if (section.kind != SectionKind::kQuotes || !data.ok || data.layout != DataLayout::kQuotes) return rows;
  for (const std::string& symbol : section.symbols) {
    QuoteRow row;
    row.symbol = symbol;
    for (const DataQuote& quote : data.quotes) {
      if (quote.symbol != symbol) continue;
      row.price = quote.price;
      row.change = quote.change;
      row.present = true;
      break;
    }
    rows.push_back(std::move(row));
  }
  return rows;
}

SectionData ReadSectionData(std::string_view text) {
  SectionData data;
  if (text.size() > kMaxSectionDataBytes) {
    data.problem = "printed more than 64 KiB";
    return data;
  }
  if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);  // a byte order mark, which some shells' tools write first
  ParseOptions options;
  options.json_strict = true;
  options.max_bytes = kMaxSectionDataBytes;
  const ParseResult parsed = ParseJsonc(text, options);
  if (!parsed.ok) {
    // The parser's own words may quote what was printed (a member's name), so only the place is given.
    data.problem = "is not JSON (line " + std::to_string(parsed.error.line) + ", column " + std::to_string(parsed.error.column) + ")";
    return data;
  }
  const Value& root = parsed.value;
  if (!root.IsTable()) {
    data.problem = "is not a JSON object";
    return data;
  }
  const Value* version = root.Find("v");
  if (version == nullptr || !version->IsInteger() || version->integer_value() != 1) {
    data.problem = "needs \"v\": 1";
    return data;
  }
  const Value* layout = root.Find("layout");
  const std::string layout_name = layout != nullptr && layout->IsString() ? layout->string_value() : std::string();
  const auto warn = [&](std::string line) {
    if (data.warnings.size() < kMaxDataWarnings) data.warnings.push_back(std::move(line));
  };
  if (const Value* updated = root.Find("updated")) {
    data.updated = updated->IsString() ? ParseIsoTime(updated->string_value()) : std::nullopt;
    if (!data.updated) warn("updated is not a time such as 2026-12-13T08:00:00Z, so it is ignored");
  }
  if (layout_name == "list") {
    data.layout = DataLayout::kList;
    const Value* items = root.Find("items");
    if (items == nullptr || !items->IsArray()) {
      data.problem = "a list has \"items\"";
      return data;
    }
    DataWarner warner(&data, "items");
    for (size_t i = 0; i < items->size(); ++i) {
      if (data.items.size() >= kMaxListLayoutItems) {
        data.ignored = items->size() - i;
        break;
      }
      DataItem item;
      std::string why;
      if (ReadListItem(items->item(i), &item, &why)) {
        data.items.push_back(std::move(item));
      } else {
        warner.Drop(i, why);
      }
    }
  } else if (layout_name == "stat") {
    data.layout = DataLayout::kStat;
    const Value* stats = root.Find("stats");
    if (stats == nullptr || !stats->IsArray()) {
      data.problem = "a stat has \"stats\"";
      return data;
    }
    DataWarner warner(&data, "stats");
    for (size_t i = 0; i < stats->size(); ++i) {
      if (data.stats.size() >= kMaxStatLayoutRows) {
        data.ignored = stats->size() - i;
        break;
      }
      DataStat stat;
      std::string why;
      if (ReadStat(stats->item(i), &stat, &why)) {
        data.stats.push_back(std::move(stat));
      } else {
        warner.Drop(i, why);
      }
    }
  } else if (layout_name == "quotes") {
    data.layout = DataLayout::kQuotes;
    const Value* quotes = root.Find("quotes");
    if (quotes == nullptr || !quotes->IsArray()) {
      data.problem = "quotes has \"quotes\"";
      return data;
    }
    DataWarner warner(&data, "quotes");
    for (size_t i = 0; i < quotes->size(); ++i) {
      if (data.quotes.size() >= kMaxQuoteRows) {
        data.ignored = quotes->size() - i;
        break;
      }
      DataQuote quote;
      std::string why;
      if (ReadQuote(quotes->item(i), &quote, &why)) {
        data.quotes.push_back(std::move(quote));
      } else {
        warner.Drop(i, why);
      }
    }
  } else if (layout_name == "table") {
    data.layout = DataLayout::kTable;
    if (!ReadTable(root, &data)) return data;
  } else if (layout_name == "text") {
    data.layout = DataLayout::kText;
    const Value* paragraph = root.Find("text");
    std::string why;
    if (paragraph == nullptr) {
      data.problem = "a text has \"text\"";
      return data;
    }
    if (!ReadPlain(*paragraph, kMaxDataParagraphBytes, false, &data.text, &why)) {
      data.problem = "\"text\" " + why;
      return data;
    }
  } else {
    data.problem = "\"layout\" must be list, table, stat, text or quotes";
    return data;
  }
  data.ok = true;
  return data;
}

}  // namespace crescent::config
