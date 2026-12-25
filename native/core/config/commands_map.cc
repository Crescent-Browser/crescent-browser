// Copyright 2026 Crescent Authors. MIT License.
// commands.jsonc: see commands_map.h.
#include "native/core/config/commands_map.h"

#include "native/core/config/command_registry.h"
#include "native/core/config/mode_ids.h"
#include "native/core/config/places.h"
#include "native/core/config/program_rules.h"
#include "native/core/config/secrets.h"
#include "native/core/config/templates.h"

#include <algorithm>
#include <cstdint>
#include <unordered_map>
#include <utility>

#include "native/core/config/links_map.h"  // FoldName, kMaxFileNameBytes

static_assert(crescent::config::kMaxCommandArgs == crescent::config::kMaxTemplateArgs, "a run uses the one argument cap");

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

// Every problem, in the order they are found. Nothing is capped here: ResolveCommands sorts them by place in the list and keeps the first kMaxCommandsWarnings,
// and a caller that puts the problems of two files together (CombineCommandFiles) works from all of them, before any cap.
class Problems {
 public:
  void Add(CommandDiagnosticKind kind, size_t at, size_t number, bool shipped, std::string text, std::optional<std::string> key = std::nullopt) {
    list_.push_back(CommandDiagnostic{kind, at, number, shipped, std::move(text), std::move(key)});
  }
  std::vector<CommandDiagnostic> list_;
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

// Whose template this is. An entry's own works from the page ({url}, {host}, {title}); a provider's Return action works from the row the person chose ({value} and
// {label}) and what they typed ({query}), and never from the page.
enum class Scope { kCommand, kRow };

// What a page address may hold: a url entry's placeholders ({query}, {url}, {host}), and {title} in an open; in a provider's Return action, {query}, {value} and
// {label}. The scanner's own check of the site stays off: the site is checked after the scheme, in its own sentence, and a placeholder that does not exist is said first.
TemplateAllow WebAddressAllow(bool allow_title, Scope scope) {
  TemplateAllow allow = scope == Scope::kRow ? ProviderOpenAllow() : CommandUrlAllow();
  allow.url_host = false;
  allow.title = allow_title && scope == Scope::kCommand;
  return allow;
}

// The address's placeholders, read by ScanTemplate and worded as a url entry has always worded them. `allow_title` is an open URL. {secret:NAME} is refused.
bool CheckPlaceholders(std::string_view url, std::string_view label, bool allow_title, Scope scope, bool* uses_query, bool* uses_page, bool* uses_title,
                       std::string* problem) {
  // The two sentences already shipped for a url entry: "placeholders are … and …" and "use … or …". An open URL adds {title}. A row's address has its own three.
  const bool row = scope == Scope::kRow;
  const char* are = row ? "{query}, {value} and {label}" : allow_title ? "{query}, {url}, {host} or {title}" : "{query}, {url} and {host}";
  const char* use = row ? "{query}, {value} or {label}" : allow_title ? "{query}, {url}, {host} or {title}" : "{query}, {url} or {host}";
  const TemplateScan scan = ScanTemplate(url, WebAddressAllow(allow_title, scope));
  switch (scan.kind) {
    case TemplateProblemKind::kNone:
      break;
    case TemplateProblemKind::kStrayClose:
      *problem = std::string(label) + " has a } with no { before it; placeholders are " + are;
      return false;
    case TemplateProblemKind::kUnclosed:
      *problem = std::string(label) + " has a { with no } after it; placeholders are " + are;
      return false;
    case TemplateProblemKind::kSecret:
      *problem = kSecretTemplateMessage;
      return false;
    case TemplateProblemKind::kNotAPlaceholder:
    case TemplateProblemKind::kNotHere:
    case TemplateProblemKind::kPlaceName:
      *problem = std::string(label) + " has {" + Shown(scan.name) + "}, which isn't a placeholder; use " + use;
      return false;
    case TemplateProblemKind::kHostBrace:
      *problem = "a placeholder can't be part of the site name; write it after the first /";
      return false;
    case TemplateProblemKind::kPlaceAtStart:
      *problem = std::string(label) + " has a place, which isn't a placeholder here; use " + use;
      return false;
  }
  for (const PlaceholderUse& placeholder : scan.placeholders) {
    if (placeholder.kind == PlaceholderKind::kQuery) *uses_query = true;
    if (placeholder.kind == PlaceholderKind::kUrl || placeholder.kind == PlaceholderKind::kHost) *uses_page = true;
    if (placeholder.kind == PlaceholderKind::kTitle) *uses_title = true;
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

constexpr int kMinStepWaitMs = 50;
constexpr int kMaxStepWaitMs = 5000;

struct WebAddress {
  bool ok = false;
  std::string url;
  bool uses_query = false;
  bool uses_page = false;
  bool uses_title = false;
  std::string problem;
};

// One checker for a page address, whether it was written as `url` or as `open`. `label` is the word the warning uses.
WebAddress ReadWebAddress(std::string_view raw, std::string_view label, bool allow_title, Scope scope) {
  WebAddress out;
  const std::string_view trimmed = Trim(raw);
  if (trimmed.empty()) {
    out.problem = std::string(label) + " is empty";
    return out;
  }
  if (trimmed.size() > kMaxCommandUrlBytes) {
    out.problem = std::string(label) + " is longer than " + std::to_string(kMaxCommandUrlBytes) + " bytes";
    return out;
  }
  bool has_blank = false;
  for (const char c : trimmed) has_blank = has_blank || static_cast<unsigned char>(c) <= 0x20 || static_cast<unsigned char>(c) == 0x7F;
  if (has_blank) {
    out.problem = std::string(label) + " has a space or a control character; write a space as %20";
    return out;
  }
  size_t scheme_length = 0;
  if (trimmed.size() >= 8 && EqualsIgnoreCaseAscii(trimmed.substr(0, 8), "https://")) scheme_length = 8;
  else if (trimmed.size() >= 7 && EqualsIgnoreCaseAscii(trimmed.substr(0, 7), "http://")) scheme_length = 7;
  if (scheme_length == 0) {
    out.problem = std::string(label) + " must start with https:// or http://";
    return out;
  }
  if (!CheckPlaceholders(trimmed, label, allow_title, scope, &out.uses_query, &out.uses_page, &out.uses_title, &out.problem)) return out;
  const std::string_view after_scheme = trimmed.substr(scheme_length);
  const std::string_view authority = after_scheme.substr(0, after_scheme.find_first_of("/?#"));
  if (authority.empty()) {
    out.problem = std::string(label) + " has no site after " + std::string(trimmed.substr(0, scheme_length));
    return out;
  }
  if (authority.find_first_of("{}") != std::string_view::npos) {
    out.problem = "a placeholder can't be part of the site name; write it after the first /";
    return out;
  }
  if (authority.find('@') != std::string_view::npos) {
    out.problem = std::string(label) + " can't hold a user name or password";
    return out;
  }
  out.ok = true;
  out.url = std::string(trimmed);
  return out;
}

struct ActionRead {
  bool ok = false;
  std::string problem;
  std::string warn;  // the entry stays, and this is said when the places are being checked
  bool uses_query = false;
  bool uses_page = false;
  bool uses_title = false;
  bool local_only = false;
  bool inert = false;
  std::string inert_code;
  std::string status;
};

PlaceInputs InputsOf(const CommandContext* context) {
  PlaceInputs inputs;
  inputs.os = context && context->windows ? Os::kWindows : Os::kLinux;
  if (context == nullptr) return inputs;
  inputs.home = context->home;
  inputs.downloads = context->downloads;
  inputs.documents = context->documents;
  inputs.desktop = context->desktop;
  inputs.config_folder = context->config_folder;
  inputs.paths = context->paths;
  return inputs;
}

// A folder word or ~/ whose folder this check was not given. The form is valid; it is not a mistake in the file.
bool PlaceFormWaits(std::string_view text, const PlaceInputs& inputs, PlaceUse use) {
  if (text.starts_with("~/")) return inputs.home.empty();
  if (use == PlaceUse::kProgram && IsScriptsPath(text)) return !IsAbsolutePath(inputs.os, inputs.config_folder);
  const auto waits = [&](std::string_view word, const std::string& folder) {
    const std::string bare = std::string("{") + std::string(word) + "}";
    return folder.empty() && (text == bare || text.starts_with(bare + "/"));
  };
  return waits("home", inputs.home) || waits("downloads", inputs.downloads) || waits("documents", inputs.documents) || waits("desktop", inputs.desktop);
}

std::string PlaceProblem(const ResolvedPlace& place, PlaceUse use) {
  if (!place.message.empty()) return place.message;
  if (place.reason == PlaceReason::kDotDot) return "a path cannot contain ..";
  if (place.reason == PlaceReason::kEmpty) return "the path is empty";
  if (use == PlaceUse::kProgram) return kBareProgramMessage;
  return "a path must be absolute, start with ~/, or name a place";
}

TemplateAllow PathTemplateAllow() {
  TemplateAllow allow;
  allow.path = true;
  allow.folders = true;
  allow.places_at_start = true;
  return allow;
}

// `text` is judged exactly as it is given: the caller trims what it keeps trimmed (a program, an open path) and passes an argument as it was written.
// `check_length` is false for a run argument: FillArguments has measured it already, by what is written outside the placeholders, and the text given here has a
// stand-in word in each placeholder, which is not the argument's length.
ActionRead DecidePlace(std::string_view text, PlaceUse use, const CommandContext* context, bool check_length = true) {
  ActionRead read;
  if (HasControlLike(text)) {
    read.problem = "the path has a control character";
    return read;
  }
  if (check_length && text.size() > kMaxTemplateArgBytes) {
    read.problem = "the path is longer than " + std::to_string(kMaxTemplateArgBytes) + " bytes";
    return read;
  }
  const PlaceInputs inputs = InputsOf(context);
  const ResolvedPlace place = ResolvePlace(text, inputs, use);
  if (place.ok) {
    read.ok = true;
    read.local_only = place.local_only;
    return read;
  }
  if (place.inert) {
    read.ok = true;
    read.inert = true;
    read.status = place.message;
    read.inert_code = place.inert_code;
    if (context && context->check_places) read.warn = place.message;
    return read;
  }
  if (place.reason == PlaceReason::kNotAbsolute && PlaceFormWaits(text, inputs, use)) {
    read.ok = true;
    return read;
  }
  read.problem = PlaceProblem(place, use);
  return read;
}

// The scanner's sentence, with a name the person wrote shown as every warning shows it: control characters become spaces and a long name is cut, so a name never
// puts a line break or a page of text into a status.
std::string TemplateProblem(TemplateProblemKind kind, const std::string& name, const std::string& problem) {
  switch (kind) {
    case TemplateProblemKind::kNotAPlaceholder: return "{" + Shown(name) + "} is not a placeholder";
    case TemplateProblemKind::kNotHere: return "{" + Shown(name) + "} is not a placeholder here";
    case TemplateProblemKind::kPlaceName: return "{" + Shown(name) + "} is not a place name";
    case TemplateProblemKind::kNone:
    case TemplateProblemKind::kHostBrace:
    case TemplateProblemKind::kStrayClose:
    case TemplateProblemKind::kUnclosed:
    case TemplateProblemKind::kSecret:
    case TemplateProblemKind::kPlaceAtStart: break;
  }
  return problem;
}

// An `open` path: a place (and nothing else in braces), a ~/ or a full path.
ActionRead ReadPath(std::string_view text, PlaceUse use, const CommandContext* context) {
  const TemplateScan scan = ScanTemplate(text, PathTemplateAllow());
  if (!scan.problem.empty()) {
    ActionRead read;
    read.problem = TemplateProblem(scan.kind, scan.name, scan.problem);
    return read;
  }
  return DecidePlace(text, use, context);
}

void KeepPlace(const ActionRead& place, ActionRead* read) {
  if (place.local_only) read->local_only = true;
  if (place.inert && !read->inert) {
    read->inert = true;
    read->inert_code = place.inert_code;
    read->status = place.status;
    read->warn = place.warn;
  }
}

std::optional<OpenIn> ParseOpenIn(std::string_view text) {
  if (text == "tab") return OpenIn::kTab;
  if (text == "background") return OpenIn::kBackground;
  if (text == "split") return OpenIn::kSplit;
  if (text == "window") return OpenIn::kWindow;
  return std::nullopt;
}

ActionRead ReadOpenValue(const Value& value, const CommandContext* context, OpenSpec* spec, Scope scope) {
  ActionRead read;
  if (value.IsString()) {
    const WebAddress web = ReadWebAddress(value.string_value(), "open", true, scope);
    if (!web.ok) {
      read.problem = web.problem;
      return read;
    }
    spec->url = web.url;
    spec->uses_query = web.uses_query;
    spec->uses_page = web.uses_page;
    spec->uses_title = web.uses_title;
    read.uses_query = web.uses_query;
    read.uses_page = web.uses_page;
    read.uses_title = web.uses_title;
    read.ok = true;
    return read;
  }
  if (!value.IsTable()) {
    read.problem = "open must be a url or an object { \"url\": ... } or { \"path\": ... }";
    return read;
  }
  for (size_t k = 0; k < value.size(); ++k) {
    const std::string& key = value.key(k);
    if (key != "url" && key != "path" && key != "in" && key != "space") {
      read.problem = "open has unknown key " + Quoted(key) + "; use url, path, in and space";
      return read;
    }
  }
  const bool has_url = value.Find("url") != nullptr;
  const bool has_path = value.Find("path") != nullptr;
  if (has_url && has_path) {
    read.problem = "open has both url and path; write one of them";
    return read;
  }
  if (!has_url && !has_path) {
    read.problem = "open needs a url or a path";
    return read;
  }
  if (has_path && (value.Find("in") != nullptr || value.Find("space") != nullptr)) {
    read.problem = "open path takes no in or space; a file opens with the system's app";
    return read;
  }
  if (has_url) {
    const Value* url_value = value.Find("url");
    if (!url_value->IsString()) {
      read.problem = "open url must be text in quotes";
      return read;
    }
    const WebAddress web = ReadWebAddress(url_value->string_value(), "open", true, scope);
    if (!web.ok) {
      read.problem = web.problem;
      return read;
    }
    spec->url = web.url;
    spec->uses_query = web.uses_query;
    spec->uses_page = web.uses_page;
    spec->uses_title = web.uses_title;
    read.uses_query = web.uses_query;
    read.uses_page = web.uses_page;
    read.uses_title = web.uses_title;
  } else {
    const Value* path_value = value.Find("path");
    if (!path_value->IsString()) {
      read.problem = "open path must be text in quotes";
      return read;
    }
    const std::string path(Trim(path_value->string_value()));
    const ActionRead place = ReadPath(path, PlaceUse::kPath, context);
    if (!place.ok) {
      read.problem = place.problem;
      return read;
    }
    spec->path = path;
    spec->local_only = place.local_only;
    spec->inert = place.inert;
    spec->inert_code = place.inert_code;
    spec->status = place.status;
    KeepPlace(place, &read);
  }
  if (const Value* in_value = value.Find("in")) {
    if (!in_value->IsString()) {
      read.problem = "in must be tab, background, split or window";
      return read;
    }
    const std::optional<OpenIn> parsed = ParseOpenIn(Trim(in_value->string_value()));
    if (!parsed) {
      read.problem = "in must be tab, background, split or window";
      return read;
    }
    spec->in = *parsed;
    spec->in_set = true;
  }
  if (const Value* space_value = value.Find("space")) {
    if (!space_value->IsString()) {
      read.problem = "space must be a Space's name in quotes";
      return read;
    }
    const std::string_view name = TrimUnicode(space_value->string_value());
    if (name.empty()) {
      read.problem = "space is empty";
      return read;
    }
    if (name.size() > kMaxFileNameBytes) {
      read.problem = "space is longer than " + std::to_string(kMaxFileNameBytes) + " bytes";
      return read;
    }
    if (HasControlLike(name)) {
      read.problem = "space has a line break or another control character";
      return read;
    }
    spec->space = std::string(name);
  }
  read.ok = true;
  return read;
}

// A run's argument is filled when the command runs. Here only the shape of its path is judged (where it starts, and no ..), so each placeholder that is not a place
// is a word with no separator and no dot: the places helper turns away a brace it did not write, and the argument has already been scanned for its braces.
std::string WithWordsFilled(std::string_view text) {
  const std::optional<std::string> word = std::string("x");
  TemplateValues values;
  values.query = word;
  values.url = word;
  values.host = word;
  values.title = word;
  values.space = word;
  values.date = word;
  values.time = word;
  values.value = word;
  values.label = word;
  return FillTemplate(text, values);
}

bool ArgHasPlace(const TemplateScan& scan) {
  for (const PlaceholderUse& use : scan.placeholders) {
    if (use.kind == PlaceholderKind::kPath || use.kind == PlaceholderKind::kHome || use.kind == PlaceholderKind::kDownloads || use.kind == PlaceholderKind::kDocuments ||
        use.kind == PlaceholderKind::kDesktop) {
      return true;
    }
  }
  return false;
}

void NotePlaceholder(PlaceholderKind kind, ActionRead* read) {
  if (kind == PlaceholderKind::kQuery) read->uses_query = true;
  if (kind == PlaceholderKind::kUrl || kind == PlaceholderKind::kHost) read->uses_page = true;
  if (kind == PlaceholderKind::kTitle) read->uses_title = true;
}

// An argument list that starts a program, and which placeholders its arguments may hold: a run entry's or a run step's (the page's), the run a provider's Return action
// does (what was typed, and the row's {value} and {label}), and a provider's own program (what was typed, and nothing else). `label` is the word a warning uses.
struct ArgvRules {
  TemplateAllow allow;
  std::string label;
  std::string example;
};

ArgvRules CommandArgv() { return {CommandRunAllow(), "run", "[\"scripts/add-note\", \"{url}\"]"}; }

ArgvRules RowArgv() {
  TemplateAllow allow = CommandRunAllow();
  allow.url = false;
  allow.host = false;
  allow.title = false;
  allow.space = false;
  allow.date = false;
  allow.time = false;
  allow.value = true;
  allow.label = true;
  return {allow, "run", "[\"scripts/open-ticket\", \"{value}\"]"};
}

ArgvRules ProviderArgv() { return {ProviderRunAllow(), "provider.run", "[\"scripts/jira-search\", \"{query}\"]"}; }

ActionRead ReadArgv(const Value& list, const CommandContext* context, std::vector<std::string>* argv, const ArgvRules& rules) {
  ActionRead read;
  if (!list.IsArray()) {
    read.problem = rules.label + " must be a list of arguments in quotes, such as " + rules.example;
    return read;
  }
  if (list.size() == 0) {
    read.problem = rules.label + " needs a program";
    return read;
  }
  std::vector<std::string> words;
  for (size_t a = 0; a < list.size(); ++a) {
    if (!list.item(a).IsString()) {
      read.problem = rules.label + " must be a list of arguments in quotes";
      return read;
    }
    words.push_back(list.item(a).string_value());
  }
  // The program is trimmed once, here, and every check below reads the bytes that are kept: spaces around a program are never part of its path. An argument is kept
  // as it was written, and is checked as it was written.
  words[0] = std::string(Trim(words[0]));
  // The count, the length and which placeholder argv[0] may hold are FillArguments' rules. The length counts what is written outside the placeholders: the text that
  // fills one is not known until the entry runs, and the limit on the filled text is CheckFilledPathArgument's and the runner's.
  const FilledArgs filled = FillArguments(words, TemplateValues(), rules.allow, ArgumentLength::kLiteral);
  if (!filled.ok) {
    read.problem = TemplateProblem(filled.kind, filled.name, filled.problem);
    if (filled.kind == TemplateProblemKind::kNotHere && rules.label == "provider.run") read.problem = "provider.run may use {query} only; " + read.problem;
    return read;
  }
  const Os os = InputsOf(context).os;
  for (size_t a = 0; a < words.size(); ++a) {
    if (a == 0) {
      const ActionRead place = DecidePlace(words[a], PlaceUse::kProgram, context);
      if (!place.ok) {
        read.problem = place.problem;
        return read;
      }
      KeepPlace(place, &read);
      continue;
    }
    const TemplateScan scan = ScanTemplate(words[a], rules.allow);
    for (const PlaceholderUse& use : scan.placeholders) NotePlaceholder(use.kind, &read);
    // A place, a ~/ or a full path is judged by the same places helper as every other path: `..` in it is refused as it is in `~/` and `{path:name}`, and a full path
    // works on this computer only, which the entry says (local_only). The argument was scanned above with the placeholders a run allows, so {date} or {title} after a
    // place is as valid here as it is in any other argument: only the path itself is checked now.
    if (ArgHasPlace(scan) || words[a].starts_with("~/") || IsAbsolutePath(os, words[a])) {
      const ActionRead place = DecidePlace(WithWordsFilled(words[a]), PlaceUse::kPath, context, /*check_length=*/false);
      if (!place.ok) {
        read.problem = place.problem;
        return read;
      }
      KeepPlace(place, &read);
    }
  }
  *argv = std::move(words);
  read.ok = true;
  return read;
}

bool TakeOptional(const Value& object, bool* optional, std::string* problem) {
  const Value* value = object.Find("optional");
  if (value == nullptr) return true;
  if (!value->IsBool()) {
    *problem = "optional must be true or false";
    return false;
  }
  *optional = value->bool_value();
  return true;
}

ActionRead ReadStep(const Value& value, size_t index, const CommandContext* context, CommandStep* step, Scope scope) {
  ActionRead read;
  const std::string where = "step " + std::to_string(index + 1);
  if (value.IsNull()) {
    read.problem = where + " is null";
    return read;
  }
  if (value.IsString()) {
    const std::string_view id = Trim(value.string_value());
    if (id.empty()) {
      read.problem = where + " is empty";
      return read;
    }
    step->kind = StepKind::kCommand;
    step->command = std::string(id);
    read.ok = true;
    return read;
  }
  if (!value.IsTable()) {
    read.problem = where + " isn't a command or an object";
    return read;
  }
  for (size_t k = 0; k < value.size(); ++k) {
    const std::string& key = value.key(k);
    if (key != "command" && key != "optional" && key != "open" && key != "run" && key != "wait" && key != "wait_ms" && key != "mode") {
      read.problem = where + " has unknown key " + Quoted(key);
      return read;
    }
  }
  int actions = 0;
  for (const char* key : {"command", "open", "run", "wait_ms", "mode"}) {
    if (value.Find(key) != nullptr) ++actions;
  }
  if (actions == 0) {
    read.problem = where + " needs a command, an open, a run, a wait_ms or a mode";
    return read;
  }
  if (actions > 1) {
    read.problem = where + " has more than one action; write exactly one of command, open, run, wait_ms and mode";
    return read;
  }
  if (!TakeOptional(value, &step->optional, &read.problem)) return read;
  if (const Value* wait = value.Find("wait")) {
    if (value.Find("run") == nullptr) {
      read.problem = where + ": wait is only for a run step";
      return read;
    }
    if (!wait->IsBool()) {
      read.problem = where + ": wait must be true or false";
      return read;
    }
    step->wait = wait->bool_value();
  }
  if (const Value* command = value.Find("command")) {
    if (!command->IsString()) {
      read.problem = where + ": command must be text in quotes";
      return read;
    }
    const std::string_view id = Trim(command->string_value());
    if (id.empty()) {
      read.problem = where + " needs a command";
      return read;
    }
    step->kind = StepKind::kCommand;
    step->command = std::string(id);
  } else if (const Value* open = value.Find("open")) {
    step->kind = StepKind::kOpen;
    const ActionRead opened = ReadOpenValue(*open, context, &step->open, scope);
    if (!opened.ok) {
      read.problem = where + ": " + opened.problem;
      return read;
    }
    read = opened;
    read.ok = true;
    step->local_only = opened.local_only;
    step->inert = opened.inert;
    step->inert_code = opened.inert_code;
    step->status = opened.status;
  } else if (const Value* run = value.Find("run")) {
    step->kind = StepKind::kRun;
    const ActionRead args = ReadArgv(*run, context, &step->argv, scope == Scope::kRow ? RowArgv() : CommandArgv());
    if (!args.ok) {
      read.problem = where + ": " + args.problem;
      return read;
    }
    read = args;
    read.ok = true;
    step->local_only = args.local_only;
    step->inert = args.inert;
    step->inert_code = args.inert_code;
    step->status = args.status;
  } else if (const Value* wait_ms = value.Find("wait_ms")) {
    if (!wait_ms->IsInteger()) {
      read.problem = where + ": wait_ms must be a whole number of milliseconds, from " + std::to_string(kMinStepWaitMs) + " to " + std::to_string(kMaxStepWaitMs);
      return read;
    }
    const int64_t ms = wait_ms->integer_value();
    if (ms < kMinStepWaitMs || ms > kMaxStepWaitMs) {
      read.problem = where + ": wait_ms must be from " + std::to_string(kMinStepWaitMs) + " to " + std::to_string(kMaxStepWaitMs);
      return read;
    }
    step->kind = StepKind::kWait;
    step->wait_ms = static_cast<int>(ms);
  } else if (const Value* mode = value.Find("mode")) {
    // Whether modes/ has this mode is asked when the step runs, as modes/ can change without commands.jsonc.
    const std::string_view id = mode->IsString() ? Trim(mode->string_value()) : std::string_view();
    if (id != kModeOff && !IsModeId(id)) {
      read.problem = where + ": mode must be a mode's name in quotes (modes/<name>.toml), or \"off\"";
      return read;
    }
    step->kind = StepKind::kMode;
    step->mode = std::string(id);
  }
  read.ok = true;
  return read;
}

ActionRead ReadSteps(const Value& list, const CommandContext* context, std::vector<CommandStep>* steps, Scope scope) {
  ActionRead read;
  if (!list.IsArray()) {
    read.problem = "steps must be a list";
    return read;
  }
  if (list.size() == 0) {
    read.problem = "steps needs at least one step";
    return read;
  }
  if (list.size() > kMaxCommandSteps) {
    read.problem = "has " + std::to_string(list.size()) + " steps; at most " + std::to_string(kMaxCommandSteps) + " are allowed";
    return read;
  }
  steps->reserve(list.size());  // at most kMaxCommandSteps, checked above: no regrowth, and no step moved twice
  for (size_t s = 0; s < list.size(); ++s) {
    CommandStep step;
    const ActionRead one = ReadStep(list.item(s), s, context, &step, scope);
    if (!one.ok) {
      read.problem = one.problem;
      return read;
    }
    if (one.uses_query) read.uses_query = true;
    if (one.uses_page) read.uses_page = true;
    if (one.uses_title) read.uses_title = true;
    if (one.local_only) read.local_only = true;
    if (one.inert && !read.inert) {
      read.inert = true;
      read.inert_code = one.inert_code;
      read.status = one.status;
      read.warn = one.warn;
    }
    steps->push_back(std::move(step));
  }
  read.ok = true;
  return read;
}

// One of the provider's numbers, when it is written: a whole number inside its range.
bool ReadProviderNumber(const Value& table, const char* key, int64_t min, int64_t max, int* out, std::string* problem) {
  const Value* value = table.Find(key);
  if (value == nullptr) return true;
  const std::string wrong = std::string("provider.") + key + " must be a whole number from " + std::to_string(min) + " to " + std::to_string(max);
  if (!value->IsInteger() || value->integer_value() < min || value->integer_value() > max) {
    *problem = wrong;
    return false;
  }
  *out = static_cast<int>(value->integer_value());
  return true;
}

// The `provider` object: the program, which is read like a run entry's argument list (with {query} and nothing else but a leading place), and the four numbers. What
// Return does with a row is the entry's own open, run or steps, read by the caller.
ActionRead ReadProvider(const Value& value, const CommandContext* context, ProviderSpec* spec) {
  ActionRead read;
  if (!value.IsTable()) {
    read.problem = "provider must be an object, such as { \"run\": [\"scripts/jira-search\", \"{query}\"] }";
    return read;
  }
  for (size_t k = 0; k < value.size(); ++k) {
    const std::string& key = value.key(k);
    if (key != "run" && key != "min_chars" && key != "timeout_ms" && key != "cache_seconds" && key != "max_rows") {
      read.problem = "provider has unknown key " + Quoted(key) + "; use " + kProviderKeys;
      return read;
    }
  }
  const Value* run = value.Find("run");
  if (run == nullptr) {
    read.problem = "provider needs run, the program that prints the rows, such as [\"scripts/jira-search\", \"{query}\"]";
    return read;
  }
  const ProgramLimits limits = LimitsFor(ScriptKind::kProvider);
  spec->timeout_ms = limits.timeout_ms;
  if (!ReadProviderNumber(value, "min_chars", 0, kProviderMaxMinChars, &spec->min_chars, &read.problem) ||
      !ReadProviderNumber(value, "timeout_ms", limits.min_timeout_ms, limits.max_timeout_ms, &spec->timeout_ms, &read.problem) ||
      !ReadProviderNumber(value, "cache_seconds", 0, kProviderMaxCacheSeconds, &spec->cache_seconds, &read.problem) ||
      !ReadProviderNumber(value, "max_rows", 1, kProviderMaxMaxRows, &spec->max_rows, &read.problem)) {
    return read;
  }
  read = ReadArgv(*run, context, &spec->argv, ProviderArgv());
  return read;
}

std::string JoinKeys(const std::vector<const char*>& keys) {
  std::string out;
  for (size_t n = 0; n < keys.size(); ++n) {
    if (n > 0) out += n + 1 == keys.size() ? " and " : ", ";
    out += keys[n];
  }
  return out;
}

ActionRead ReadTimeout(const Value& value, int* seconds) {
  ActionRead read;
  if (!value.IsInteger()) {
    read.problem = "timeout must be a whole number of seconds";
    return read;
  }
  const ProgramLimits limits = LimitsFor(ScriptKind::kCommand);
  const int64_t min_s = limits.min_timeout_ms / 1000;
  const int64_t max_s = limits.max_timeout_ms / 1000;
  const int64_t written = value.integer_value();
  if (written < min_s || written > max_s) {
    read.problem = "timeout must be from " + std::to_string(min_s) + " to " + std::to_string(max_s) + " seconds";
    return read;
  }
  *seconds = static_cast<int>(written);
  read.ok = true;
  return read;
}

std::optional<CommandNotify> ParseNotify(std::string_view text) {
  if (text == "failure") return CommandNotify::kFailure;
  if (text == "always") return CommandNotify::kAlways;
  if (text == "never") return CommandNotify::kNever;
  return std::nullopt;
}

bool RunsProgram(const CommandEntry& entry) {
  if (entry.kind == CommandKind::kRun || entry.kind == CommandKind::kProvider) return true;
  if (entry.kind != CommandKind::kSteps) return false;
  for (const CommandStep& step : entry.steps) {
    if (step.kind == StepKind::kRun) return true;
  }
  return false;
}

// An entry that read cleanly on its own, waiting to be decided with the others.
struct Slot {
  CommandEntry entry;
  size_t index = 0;  // the entry's place in the list
  std::string note;  // the entry is kept, and this is said when the places are being checked
};

std::string EntryLine(const CommandEntry& entry, const std::string& problem) {
  return std::string(entry.shipped ? "shipped entry " : "entry ") + std::to_string(entry.number) + ": " + problem;
}

constexpr size_t kNowhere = std::string::npos;

// What the list decided for one entry that read cleanly.
enum class Fate {
  kKept,       // it holds its id and a place, and, for a chain, every step names something that can run
  kDuplicate,  // another entry holds its id
  kPastLimit,  // it holds its id, and the limit leaves it out
  kBadSteps,   // a chain that holds its id and a place but has a step that names nothing that can run: refused, and it still holds both
};

struct Decision {
  Fate fate = Fate::kKept;
  size_t holder = kNowhere;  // kDuplicate: the slot of the entry that holds the id
  std::string problem;       // kBadSteps: the sentence, without "entry N: "
};

// Rules 2 and 3 of the list (see DecideList): which entry holds each id.
struct IdHolders {
  std::unordered_map<std::string, size_t> by_id;  // the slot that holds each id
  std::vector<size_t> of_slot;                    // the slot that holds each slot's id: its own slot when it holds it
};

// Among the entries that are not chains, the first one with an id holds it. A chain holds an id only when no entry that is not a chain has it, and then only the first
// chain with it does. A chain never names a chain, so nothing here depends on what a chain's steps say, or on the order the chains are written in. One pass for each.
IdHolders FindIdHolders(const std::vector<Slot>& slots) {
  IdHolders holders;
  holders.by_id.reserve(slots.size());
  for (size_t k = 0; k < slots.size(); ++k) {
    if (slots[k].entry.kind != CommandKind::kSteps) holders.by_id.emplace(slots[k].entry.id, k);  // emplace keeps the first
  }
  for (size_t k = 0; k < slots.size(); ++k) {
    if (slots[k].entry.kind == CommandKind::kSteps) holders.by_id.emplace(slots[k].entry.id, k);  // an id an entry that is not a chain has is already there
  }
  holders.of_slot.reserve(slots.size());
  for (const Slot& slot : slots) holders.of_slot.push_back(holders.by_id.find(slot.entry.id)->second);
  return holders;
}

// Rule 4: in the order of the list, the first kMaxCommandEntries entries that hold an id are inside the limit, whatever kind they are and whether or not a chain's steps
// turn out to be good. Fills `inside` (one flag for each slot) and returns the first entry that holds an id and is left out, as a slot, or kNowhere.
size_t ApplyLimit(const IdHolders& holders, std::vector<bool>* inside) {
  inside->assign(holders.of_slot.size(), false);
  size_t counted = 0;
  size_t cut = kNowhere;
  for (size_t k = 0; k < holders.of_slot.size(); ++k) {
    if (holders.of_slot[k] != k) continue;
    if (counted < kMaxCommandEntries) (*inside)[k] = true;
    else if (cut == kNowhere) cut = k;
    ++counted;
  }
  return cut;
}

// A chain, or a provider whose Return action is steps: the entries that have steps to check.
bool HasSteps(const CommandEntry& entry) { return entry.kind == CommandKind::kSteps || (entry.kind == CommandKind::kProvider && entry.provider.action == ProviderAction::kSteps); }

// A step that names an id, not a command of the registry.
bool NamesAnEntry(const CommandStep& step) { return step.kind == StepKind::kCommand && FindCommand(step.command) == nullptr; }

std::string StepWhere(size_t index, const CommandStep& step) { return "step " + std::to_string(index + 1) + " names " + Shown(step.command); }

// Rule 5: the first step of a chain (or of a provider's Return action) that names nothing that can run, as a sentence, or an empty text when every step can. A registry
// command can, and so can an entry that is not a chain and not a provider and is inside the limit. An id that is held by a chain (the chain itself included) is a steps
// entry, and one held by a provider is a provider, wherever that entry is and whatever its steps say.
std::string FirstStepProblem(const CommandEntry& owner, const std::vector<Slot>& slots, const IdHolders& holders, const std::vector<bool>& inside) {
  for (size_t s = 0; s < owner.steps.size(); ++s) {
    const CommandStep& step = owner.steps[s];
    if (!NamesAnEntry(step)) continue;
    const auto named = holders.by_id.find(step.command);
    if (named == holders.by_id.end()) return StepWhere(s, step) + ", which is not a command";
    if (slots[named->second].entry.kind == CommandKind::kSteps) return StepWhere(s, step) + ", which is a steps entry; a step cannot run another steps entry";
    if (slots[named->second].entry.kind == CommandKind::kProvider) return StepWhere(s, step) + ", which is a provider; a step cannot run a provider";
    if (!inside[named->second]) return StepWhere(s, step) + ", which would be past the limit of " + std::to_string(kMaxCommandEntries) + " entries";
  }
  return std::string();
}

struct Decided {
  std::vector<Decision> by_slot;
  size_t cut = kNowhere;  // the first entry that holds an id and that the limit leaves out, as a slot
};

// Decides the whole list, in one pass for each rule, on the entries that read cleanly (rule 1: an entry that did not, holds no id and no place, and is not here):
//   2. Among the entries that are not chains (url, open, run and provider), the first one in the list holds its id; the others with it are duplicates of it.
//   3. A chain whose id an entry that is not a chain holds is a duplicate of that entry, whatever order they were written in. Among chains, the first holds the id.
//   4. In the order of the list, the first kMaxCommandEntries entries that hold an id are kept, chains included; the rest are past the limit.
//   5. A chain that is kept, and a provider whose Return action is steps, is good only if every step names a registry command or an entry that is not a chain, not a
//      provider and is inside the limit. One that is not good is refused with the step that is at fault, and it keeps its place and its id: a refused chain or
//      provider still counts toward the limit and still holds its id.
// A chain or a provider never depends on another, so the answer for one depends only on entries that are neither, and the order they are written in cannot change it.
Decided DecideList(const std::vector<Slot>& slots) {
  Decided decided;
  const IdHolders holders = FindIdHolders(slots);
  std::vector<bool> inside;
  decided.cut = ApplyLimit(holders, &inside);
  decided.by_slot.resize(slots.size());
  for (size_t k = 0; k < slots.size(); ++k) {
    Decision& decision = decided.by_slot[k];
    if (holders.of_slot[k] != k) {
      decision.fate = Fate::kDuplicate;
      decision.holder = holders.of_slot[k];
    } else if (!inside[k]) {
      decision.fate = Fate::kPastLimit;
    } else if (HasSteps(slots[k].entry)) {
      decision.problem = FirstStepProblem(slots[k].entry, slots, holders, inside);
      if (!decision.problem.empty()) decision.fate = Fate::kBadSteps;
    }
  }
  return decided;
}

}  // namespace

bool HasControlLikeCharacter(std::string_view text) { return HasControlLike(text); }
ProgramNameRead ReadProgramName(std::string_view program, const CommandContext* context) {
  const ActionRead place = DecidePlace(program, PlaceUse::kProgram, context);
  ProgramNameRead read;
  read.ok = place.ok;
  read.problem = place.problem;
  read.warn = place.warn;
  read.local_only = place.local_only;
  read.inert = place.inert;
  read.inert_code = place.inert_code;
  read.status = place.status;
  if (read.ok && !read.inert && program.starts_with("{path:")) read.place = ResolvePlace(program, InputsOf(context), PlaceUse::kProgram).path;
  return read;
}

ProgramListRead ReadProgramList(const Value& list, std::string_view key, std::string_view example, const CommandContext* context) {
  ProgramListRead read;
  const std::string name(key);
  if (!list.IsArray()) {
    read.problem = name + " must be a list of arguments in quotes, such as [\"" + std::string(example) + "\"]";
    return read;
  }
  if (list.size() == 0) {
    read.problem = name + " needs a program";
    return read;
  }
  std::vector<std::string> words;
  for (size_t i = 0; i < list.size(); ++i) {
    if (!list.item(i).IsString()) {
      read.problem = name + " must be a list of arguments in quotes";
      return read;
    }
    words.push_back(list.item(i).string_value());
  }
  // The program is trimmed once, here, and every check reads the bytes that are kept. An argument is kept as it was written.
  words[0] = std::string(Trim(words[0]));
  // No placeholder at all after argv[0]: FillArguments allows the program its leading {path:name} itself.
  const FilledArgs filled = FillArguments(words, TemplateValues(), TemplateAllow());
  if (!filled.ok) {
    read.problem = filled.kind == TemplateProblemKind::kNotHere ? "{" + Shown(filled.name) + "} is not a placeholder here; the arguments of " + name + " are plain text"
                                                               : TemplateProblem(filled.kind, filled.name, filled.problem);
    return read;
  }
  static_cast<ProgramNameRead&>(read) = ReadProgramName(words[0], context);
  if (read.ok) read.argv = std::move(words);
  return read;
}

bool ReadTitleKey(const Value& table, std::string_view key, size_t max_bytes, std::string* out, bool* present, std::string* problem) {
  *present = false;
  const Value* value = table.Find(key);
  if (value == nullptr) return true;
  const std::string name(key);
  if (!value->IsString()) {
    *problem = name + " must be text in quotes";
    return false;
  }
  const std::string_view trimmed = TrimUnicode(value->string_value());
  if (trimmed.empty()) {
    *problem = name + " is empty";
    return false;
  }
  if (trimmed.size() > max_bytes) {
    *problem = name + " is longer than " + std::to_string(max_bytes) + " bytes";
    return false;
  }
  if (HasControlLike(trimmed)) {
    *problem = name + " has a line break or another control character";
    return false;
  }
  *present = true;
  *out = std::string(trimmed);
  return true;
}

// The text rules a title and an alias follow, for every file that has them (menus.toml reads its titles and aliases with the same ones).
std::string_view TrimTitleText(std::string_view text) { return TrimUnicode(text); }
bool HasControlCharacter(std::string_view text) { return HasControlLike(text); }
bool IsOneWord(std::string_view text) {
  if (HasControlLike(text)) return false;
  for (size_t pos = 0; pos < text.size(); ++pos) {
    if (IsAliasSeparator(text, pos)) return false;
  }
  return true;
}
std::string ShownText(std::string_view text) { return Shown(text); }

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
      result.shipped_ids.push_back(*id);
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

CommandsOverlay CheckLocalCommands(const Value& local, const std::vector<std::string>& shipped_ids) {
  CommandsOverlay result;
  result.merged = local;
  if (!local.IsTable()) return result;
  const Value* mine = local.Find("commands");
  if (mine == nullptr || !mine->IsArray()) return result;
  // A known limit, older than DecideList: the first entry naming a shipped crescent.* id reserves it here, before its shape is read, so a broken first override makes
  // a later good one a repeat. Dormant while Crescent ships no commands; align it with DecideList when it ships some (README, "Entries").
  std::vector<std::string> used_crescent;
  for (size_t i = 0; i < mine->size(); ++i) {
    CommandOrigin origin{CommandLayer::kLocal, i + 1, std::string()};
    const std::string* id = IdOf(mine->item(i));
    if (id != nullptr && IsDottedId(*id)) {
      const std::string_view prefix = IdPrefix(*id);
      if (prefix == "crescent") {
        const bool shipped = std::find(shipped_ids.begin(), shipped_ids.end(), *id) != shipped_ids.end();
        const bool again = std::find(used_crescent.begin(), used_crescent.end(), *id) != used_crescent.end();
        if (!shipped) {
          origin.refusal = "id " + Quoted(*id) + " starts with \"crescent.\", which is only for changing an entry Crescent ships; start yours with \"user.\"";
        } else if (again) {
          origin.refusal = "id " + Quoted(*id) + " is already used by an earlier entry of this file";
        } else {
          used_crescent.push_back(*id);
        }
      } else if (prefix != "user") {
        origin.refusal = "id " + Quoted(*id) + " must start with \"user.\", such as \"user.jira\"";
      }
    }
    result.origins.push_back(std::move(origin));
  }
  return result;
}

namespace {

// A run, a provider, or a chain with a run step written in it.
bool RunsOwnProgram(const CommandEntry& entry) {
  if (entry.kind == CommandKind::kSteps) return std::ranges::any_of(entry.steps, [](const CommandStep& step) { return step.kind == StepKind::kRun; });
  return entry.kind == CommandKind::kRun || entry.kind == CommandKind::kProvider;
}

}  // namespace

CommandKeyIds KeyIdsOf(const std::vector<CommandEntry>& entries) {
  CommandKeyIds ids;
  for (const CommandEntry& entry : entries) (CommandRunsFromKey(entry) ? ids.runs : ids.waits).push_back(entry.id);
  return ids;
}

CommandsResolved ResolveCommands(const Value& merged, const SiteNormalizer& normalizer, const std::vector<CommandOrigin>* origins, const CommandContext* context) {
  CommandsResolved result;
  Problems problems;
  std::vector<Slot> slots;
  // Every problem in the order of the list (a problem of the file first), and the first kMaxCommandsWarnings of them as lines.
  const auto finish = [&]() {
    std::stable_sort(problems.list_.begin(), problems.list_.end(), [](const CommandDiagnostic& a, const CommandDiagnostic& b) {
      return (a.at == std::string::npos ? 0 : a.at + 1) < (b.at == std::string::npos ? 0 : b.at + 1);
    });
    for (const CommandDiagnostic& diagnostic : problems.list_) {
      if (result.warnings.size() < kMaxCommandsWarnings) result.warnings.push_back(diagnostic.text);
      else ++result.more_warnings;
    }
    result.diagnostics = std::move(problems.list_);
    return std::move(result);
  };
  if (!merged.IsTable()) return finish();

  for (size_t i = 0; i < merged.size(); ++i) {
    if (merged.key(i) != "commands") {
      problems.Add(CommandDiagnosticKind::kFile, std::string::npos, 0, false,
                   Quoted(merged.key(i)) + " isn't a commands.jsonc key; write the entries in a \"commands\" list", merged.key(i));
    }
  }
  const Value* list = merged.Find("commands");
  if (!list) return finish();
  if (!list->IsArray()) {
    problems.Add(CommandDiagnosticKind::kFile, std::string::npos, 0, false, "\"commands\" must be a list: [ { ... }, { ... } ]");
    return finish();
  }

  const auto normalize_site = [&](std::string_view text) -> std::optional<std::string> { return normalizer ? normalizer(text) : DefaultSite(text); };

  // Where each item was written (OverlayCommandsChecked); without it, the place in this list, as the person's file.
  const bool placed = origins && origins->size() == list->size();
  for (size_t i = 0; i < list->size(); ++i) {
    const CommandOrigin origin = placed ? (*origins)[i] : CommandOrigin{CommandLayer::kUser, i + 1, std::string()};
    const size_t number = origin.number;
    const bool shipped_entry = origin.layer == CommandLayer::kShipped;
    const auto warn = [&](const std::string& problem, CommandDiagnosticKind kind = CommandDiagnosticKind::kEntry, std::optional<std::string> key = std::nullopt) {
      problems.Add(kind, i, number, shipped_entry, Entry(origin, problem), key);
    };
    if (!origin.refusal.empty()) {
      warn(origin.refusal);
      continue;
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
      if (key != "id" && key != "title" && key != "url" && key != "open" && key != "steps" && key != "run" && key != "provider" && key != "timeout" && key != "notify" &&
          key != kSecretsKey && key != "aliases" && key != "sites") {
        warn("unknown key " + Quoted(key) + "; use " + kCommandEntryKeys, CommandDiagnosticKind::kEntry, key);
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
    // Who holds an id is not decided here: an entry is read on its own first, and the ids are decided for the whole list afterwards (DecideList).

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

    // Exactly one of url, open, steps and run. url is the page the browser opens today; the others are resolved and left inert. A provider (a `provider` object) takes
    // at most one of open, steps and run, for what Return does with a row, and no url.
    const Value* provider_value = entry.Find("provider");
    std::vector<const char*> written_kinds;
    for (const char* key : {"url", "open", "steps", "run"}) {
      if (entry.Find(key) != nullptr) written_kinds.push_back(key);
    }
    if (provider_value != nullptr) {
      if (entry.Find("url") != nullptr) {
        warn("a provider has no url; write the page as open, or leave it out to open the row's address");
        continue;
      }
      if (written_kinds.size() > 1) {
        warn("has " + JoinKeys(written_kinds) + "; a provider takes at most one of open, steps and run");
        continue;
      }
    } else {
      if (written_kinds.empty()) {
        warn("needs one of url, open, steps or run");
        continue;
      }
      if (written_kinds.size() > 1) {
        warn("has " + JoinKeys(written_kinds) + "; write exactly one of url, open, steps and run");
        continue;
      }
    }
    const bool is_run = entry.Find("run") != nullptr;
    const bool is_steps = entry.Find("steps") != nullptr;
    int timeout_s = 0;
    CommandNotify notify_value = CommandNotify::kFailure;
    if (const Value* timeout = entry.Find("timeout")) {
      if (!is_run) {
        warn(provider_value != nullptr ? "timeout is for the run that Return does; the provider's own limit is provider.timeout_ms" : "timeout is only for a run entry");
        continue;
      }
      const ActionRead timeout_read = ReadTimeout(*timeout, &timeout_s);
      if (!timeout_read.ok) {
        warn(timeout_read.problem);
        continue;
      }
    }
    if (const Value* notify = entry.Find("notify")) {
      if (!is_run && !is_steps) {
        warn(provider_value != nullptr ? "notify is for the run or steps that Return does; this provider has neither" : "notify is only for a run or a steps entry");
        continue;
      }
      if (!notify->IsString()) {
        warn("notify must be failure, always or never");
        continue;
      }
      const std::optional<CommandNotify> parsed = ParseNotify(Trim(notify->string_value()));
      if (!parsed) {
        warn("notify must be failure, always or never");
        continue;
      }
      notify_value = *parsed;
    }

    CommandEntry out;
    out.number = number;
    out.shipped = origin.layer == CommandLayer::kShipped;
    out.local = origin.layer == CommandLayer::kLocal;
    out.id = *id;
    out.title = std::string(trimmed_title);
    ActionRead action;
    if (provider_value != nullptr) {
      // The program and its numbers, then what Return does with a row. A row's templates work from the row, never from the page (Scope::kRow).
      const ActionRead program = ReadProvider(*provider_value, context, &out.provider);
      if (!program.ok) {
        warn(program.problem);
        continue;
      }
      if (const Value* open_value = entry.Find("open")) {
        action = ReadOpenValue(*open_value, context, &out.open, Scope::kRow);
        out.provider.action = ProviderAction::kOpen;
      } else if (const Value* steps_value = entry.Find("steps")) {
        action = ReadSteps(*steps_value, context, &out.steps, Scope::kRow);
        out.provider.action = ProviderAction::kSteps;
      } else if (const Value* run_value = entry.Find("run")) {
        action = ReadArgv(*run_value, context, &out.argv, RowArgv());
        out.provider.action = ProviderAction::kRun;
      } else {
        action.ok = true;
        out.provider.action = ProviderAction::kOpenAddress;
      }
      if (!action.ok) {
        warn(action.problem);
        continue;
      }
      KeepPlace(program, &action);
      out.kind = CommandKind::kProvider;
      out.uses_query = action.uses_query || program.uses_query;
      out.local_only = action.local_only;
      out.inert = action.inert;
      out.inert_code = action.inert_code;
      out.status = action.status;
    } else if (const Value* url_value = entry.Find("url")) {
      if (!url_value->IsString()) {
        warn("url must be text in quotes");
        continue;
      }
      const WebAddress web = ReadWebAddress(url_value->string_value(), "url", false, Scope::kCommand);
      if (!web.ok) {
        warn(web.problem);
        continue;
      }
      out.kind = CommandKind::kUrl;
      out.url = web.url;
      out.uses_query = web.uses_query;
      out.uses_page = web.uses_page;
    } else if (const Value* open_value = entry.Find("open")) {
      action = ReadOpenValue(*open_value, context, &out.open, Scope::kCommand);
      if (!action.ok) {
        warn(action.problem);
        continue;
      }
      out.kind = CommandKind::kOpen;
      out.uses_query = action.uses_query;
      out.uses_page = action.uses_page;
      out.uses_title = action.uses_title;
      out.local_only = action.local_only;
      out.inert = action.inert;
      out.inert_code = action.inert_code;
      out.status = action.status;
    } else if (const Value* steps_value = entry.Find("steps")) {
      action = ReadSteps(*steps_value, context, &out.steps, Scope::kCommand);
      if (!action.ok) {
        warn(action.problem);
        continue;
      }
      out.kind = CommandKind::kSteps;
      out.uses_query = action.uses_query;
      out.uses_page = action.uses_page;
      out.uses_title = action.uses_title;
      out.local_only = action.local_only;
      out.inert = action.inert;
      out.inert_code = action.inert_code;
      out.status = action.status;
    } else if (const Value* run_value = entry.Find("run")) {
      action = ReadArgv(*run_value, context, &out.argv, CommandArgv());
      if (!action.ok) {
        warn(action.problem);
        continue;
      }
      out.kind = CommandKind::kRun;
      out.uses_query = action.uses_query;
      out.uses_page = action.uses_page;
      out.uses_title = action.uses_title;
      out.local_only = action.local_only;
      out.inert = action.inert;
      out.inert_code = action.inert_code;
      out.status = action.status;
    }
    out.timeout_s = timeout_s;
    out.notify = notify_value;
    if (const Value* secrets = entry.Find(kSecretsKey)) {
      if (!RunsOwnProgram(out)) {
        warn(kSecretsNeedProgramMessage);
        continue;
      }
      std::string problem;
      if (!ReadSecretNames(*secrets, &out.secrets, &problem)) {
        warn(problem);
        continue;
      }
    }
    const bool uses_query = out.uses_query;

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
    if (out.kind == CommandKind::kProvider && aliases.empty()) {
      warn("a provider needs an alias; add one (\"aliases\": [\"jira\"]), then type it, a space and what to search for");
      continue;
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

    out.aliases = std::move(aliases);
    out.sites = std::move(sites);
    // Programs do not run on Windows yet. Whoever passes a Windows context gets the entry inert (a run entry and a provider) with the platform sentence as its status,
    // whether or not it asks for places to be checked: the browser does not, and the status is what it shows. Only `crescent config check` adds the warning.
    if (context && context->windows && RunsProgram(out) && action.warn.empty()) {
      const std::string refusal = ProgramStartRefusal(Os::kWindows, true);
      if (!refusal.empty()) {
        if (context->check_places) action.warn = refusal;
        if (out.status.empty()) out.status = refusal;
        if (out.kind == CommandKind::kRun || out.kind == CommandKind::kProvider) {
          out.inert = true;
          if (out.inert_code.empty()) out.inert_code = kInertNotRun;
        }
      }
    }
    Slot slot;
    slot.entry = std::move(out);
    slot.index = i;
    slot.note = action.warn;
    slots.push_back(std::move(slot));
  }

  // Every entry has read cleanly on its own. Now the list decides which of them are kept (DecideList): the cap counts the entries that hold an id, so an entry that
  // is refused on its own, and a duplicate, take no place, and 200 good entries after a bad one are all used.
  const Decided decided = DecideList(slots);
  const size_t cut = decided.cut == kNowhere ? std::string::npos : slots[decided.cut].index;  // the place in the list of the first entry the cap leaves out

  // What is said about each entry. Nothing is said about an entry the cap leaves out: it is not read.
  if (cut != std::string::npos) {
    std::erase_if(problems.list_, [&](const CommandDiagnostic& diagnostic) { return diagnostic.at != std::string::npos && diagnostic.at >= cut; });
  }
  for (size_t k = 0; k < slots.size(); ++k) {
    const Slot& slot = slots[k];
    if (cut != std::string::npos && slot.index >= cut) break;
    const Decision& decision = decided.by_slot[k];
    if (decision.fate == Fate::kDuplicate) {
      const CommandEntry& holder = slots[decision.holder].entry;
      problems.Add(CommandDiagnosticKind::kDuplicate, slot.index, slot.entry.number, slot.entry.shipped,
                   EntryLine(slot.entry, "id " + Quoted(slot.entry.id) + " is already used by " + (holder.shipped ? "shipped entry " : "entry ") + std::to_string(holder.number)));
    } else if (decision.fate == Fate::kBadSteps) {
      problems.Add(CommandDiagnosticKind::kStepTarget, slot.index, slot.entry.number, slot.entry.shipped, EntryLine(slot.entry, decision.problem));
    } else if (decision.fate == Fate::kKept && !slot.note.empty()) {
      problems.Add(CommandDiagnosticKind::kNote, slot.index, slot.entry.number, slot.entry.shipped, EntryLine(slot.entry, slot.note));
    }
  }
  if (cut != std::string::npos) {
    const CommandOrigin origin = placed ? (*origins)[cut] : CommandOrigin{CommandLayer::kUser, cut + 1, std::string()};
    problems.Add(CommandDiagnosticKind::kLimit, cut, origin.number, origin.layer == CommandLayer::kShipped,
                 "only the first " + std::to_string(kMaxCommandEntries) + " entries are used; the other " + std::to_string(list->size() - cut) + " are ignored");
  }
  for (size_t k = 0; k < slots.size(); ++k) {
    if (decided.by_slot[k].fate == Fate::kKept || decided.by_slot[k].fate == Fate::kBadSteps) result.placed.push_back(slots[k].entry.id);
    if (decided.by_slot[k].fate == Fate::kKept) result.entries.push_back(std::move(slots[k].entry));
  }
  return finish();
}

std::string CheckFilledPathArgument(std::string_view written, std::string_view filled, const CommandContext* context, ArgumentRole role) {
  const bool program = role == ArgumentRole::kProgram;
  const PlaceUse use = program ? PlaceUse::kProgram : PlaceUse::kPath;
  // A run's argument may hold a row's {value} and {label} when a provider's Return action wrote it (RowArgv), so the shape check reads those too.
  TemplateAllow allow = CommandRunAllow();
  allow.value = true;
  allow.label = true;
  const TemplateScan scan = ScanTemplate(written, allow);
  if (!scan.problem.empty()) return TemplateProblem(scan.kind, scan.name, scan.problem);  // not an argument ResolveCommands would have kept
  const PlaceInputs inputs = InputsOf(context);
  const bool written_as_path =
      ArgHasPlace(scan) || written.starts_with("~/") || IsAbsolutePath(inputs.os, written) || (program && IsScriptsPath(written));
  const bool filled_as_path = filled.starts_with("~/") || IsAbsolutePath(inputs.os, filled);
  // The file check counted the bytes written outside the placeholders; the limit holds for the text that was filled in.
  if (filled.size() > kMaxTemplateArgBytes) return "an argument is longer than " + std::to_string(kMaxTemplateArgBytes) + " bytes";
  if (!written_as_path) {
    if (program) return kBareProgramMessage;  // the file check refuses a bare program; a caller that skipped it is refused here too
    return filled_as_path ? "a placeholder made this argument a path; write the place or the full path in the file" : std::string();
  }
  // The file check let a place it could not resolve through (an unknown {path:name} is inert, a folder it was not told about waits). Nothing is started with such a
  // path: here the filled text must resolve, now, to a real absolute path.
  if (HasControlLike(filled)) return "the path has a control character";
  const ResolvedPlace place = ResolvePlace(filled, inputs, use);
  if (place.ok) return std::string();
  if (!place.inert && place.reason == PlaceReason::kNotAbsolute && PlaceFormWaits(filled, inputs, use)) return "the folder this path starts with is not known on this computer";
  const std::string problem = PlaceProblem(place, use);
  return problem.empty() ? std::string("the path does not name a folder on this computer") : problem;
}

namespace {

// The folders and places `context` gives, as the values a template is filled with. A folder it does not give stays as it was written, and the check refuses it.
TemplateValues PlaceValues(const CommandContext& context) {
  TemplateValues values;
  if (!context.home.empty()) values.home = context.home;
  if (!context.downloads.empty()) values.downloads = context.downloads;
  if (!context.documents.empty()) values.documents = context.documents;
  if (!context.desktop.empty()) values.desktop = context.desktop;
  const PlaceInputs inputs = InputsOf(&context);
  for (const auto& named : context.paths) {
    const ResolvedPlace place = ResolvePlace("{path:" + named.first + "}", inputs, PlaceUse::kPath);
    if (place.ok) values.paths.emplace_back(named.first, place.path);
  }
  return values;
}

// Why a placeholder of a run has no text to take, or empty when it has one (or is not a text placeholder at all).
std::string MissingText(PlaceholderKind kind, const RunTexts& texts) {
  switch (kind) {
    case PlaceholderKind::kQuery: return texts.query ? std::string() : "it needs text after its alias";
    case PlaceholderKind::kUrl: return texts.url ? std::string() : "it needs the tab to show a web page";
    case PlaceholderKind::kHost: return texts.host ? std::string() : "it needs the tab to show a web page";
    case PlaceholderKind::kTitle: return texts.title ? std::string() : "it has no tab to take a title from";
    case PlaceholderKind::kSpace: return texts.space ? std::string() : "it has no Space to take a name from";
    case PlaceholderKind::kDate: return texts.date ? std::string() : "the date is not known";
    case PlaceholderKind::kTime: return texts.time ? std::string() : "the time is not known";
    case PlaceholderKind::kValue: return texts.value ? std::string() : "it needs a row from a provider";
    case PlaceholderKind::kLabel: return texts.label ? std::string() : "it needs a row from a provider";
    case PlaceholderKind::kPath:
    case PlaceholderKind::kHome:
    case PlaceholderKind::kDownloads:
    case PlaceholderKind::kDocuments:
    case PlaceholderKind::kDesktop:
    case PlaceholderKind::kName:  // a download's name only: CommandRunAllow takes neither
    case PlaceholderKind::kSite:
    case PlaceholderKind::kSecret: break;
  }
  return std::string();
}

// What FillRunArguments may fill: a run's placeholders, and the row's {value} and {label}. Which of them a written argument may hold was judged when the file was read
// (ReadArgv); a text that was not given refuses the run (MissingText).
TemplateAllow FilledRunAllow() {
  TemplateAllow allow = CommandRunAllow();
  allow.value = true;
  allow.label = true;
  return allow;
}

}  // namespace

FilledRun FillRunArguments(const std::vector<std::string>& written, const RunTexts& texts, const CommandContext& context) {
  FilledRun out;
  if (written.empty()) {
    out.problem = "run needs a program";
    return out;
  }
  // A placeholder that needs a text the run was not given refuses the run: it is never left in an argument as it was written.
  for (const std::string& argument : written) {
    const TemplateScan scan = ScanTemplate(argument, FilledRunAllow());
    for (const PlaceholderUse& use : scan.placeholders) {
      if (std::string missing = MissingText(use.kind, texts); !missing.empty()) {
        out.problem = std::move(missing);
        return out;
      }
    }
  }
  TemplateValues values;
  values.query = texts.query;
  values.url = texts.url;
  values.host = texts.host;
  values.title = texts.title;
  values.space = texts.space;
  values.date = texts.date;
  values.time = texts.time;
  values.value = texts.value;
  values.label = texts.label;
  // A folder this computer was not given stays as it was written, and the check below refuses it.
  const TemplateValues places = PlaceValues(context);
  values.home = places.home;
  values.downloads = places.downloads;
  values.documents = places.documents;
  values.desktop = places.desktop;
  values.paths = places.paths;
  FilledArgs filled = FillArguments(written, values, FilledRunAllow());
  if (!filled.ok) {
    out.problem = TemplateProblem(filled.kind, filled.name, filled.problem);
    return out;
  }
  for (size_t i = 0; i < written.size() && i < filled.args.size(); ++i) {
    const ArgumentRole role = i == 0 ? ArgumentRole::kProgram : ArgumentRole::kArgument;
    std::string problem = CheckFilledPathArgument(written[i], filled.args[i], &context, role);
    // Nothing after this expands `~/`: there is no shell, and a program's working folder is the config folder. The program is given the full path that was checked.
    if (problem.empty() && written[i].starts_with("~/")) {
      filled.args[i] = ResolvePlace(filled.args[i], InputsOf(&context), i == 0 ? PlaceUse::kProgram : PlaceUse::kPath).path;
      if (filled.args[i].size() > kMaxTemplateArgBytes) problem = "an argument is longer than " + std::to_string(kMaxTemplateArgBytes) + " bytes";
    }
    if (!problem.empty()) {
      out.problem = (i == 0 ? std::string("the program: ") : "argument " + std::to_string(i) + ": ") + problem;
      return out;
    }
  }
  out.ok = true;
  out.argv = std::move(filled.args);
  return out;
}

namespace {

RunTexts StandInTexts() {
  RunTexts texts;
  texts.query = "x";
  texts.url = "x";
  texts.host = "x";
  texts.title = "x";
  texts.space = "x";
  texts.date = "x";
  texts.time = "x";
  texts.value = "x";
  texts.label = "x";
  return texts;
}

// "argument 2: choose a folder ..." and "the program: ..." without what is in front of the sentence.
std::string WithoutArgumentPrefix(const std::string& problem) {
  const size_t colon = problem.find(": ");
  const bool prefixed = problem.rfind("argument ", 0) == 0 || problem.rfind("the program: ", 0) == 0;
  return prefixed && colon != std::string::npos ? problem.substr(colon + 2) : problem;
}

std::string PlaceProblemOne(const CommandEntry& entry, const CommandContext& context) {
  if (entry.kind == CommandKind::kOpen && !entry.open.path.empty()) return FillOpenPath(entry.open.path, context).problem;
  if (entry.kind == CommandKind::kRun) return WithoutArgumentPrefix(FillRunArguments(entry.argv, StandInTexts(), context).problem);
  return std::string();
}

}  // namespace

FilledPath FillOpenPath(std::string_view written, const CommandContext& context) {
  FilledPath out;
  const TemplateScan scan = ScanTemplate(written, PathTemplateAllow());
  if (!scan.problem.empty()) {
    out.problem = TemplateProblem(scan.kind, scan.name, scan.problem);
    return out;
  }
  const std::string filled = FillTemplate(written, PlaceValues(context));
  if (std::string problem = CheckFilledPathArgument(written, filled, &context, ArgumentRole::kArgument); !problem.empty()) {
    out.problem = std::move(problem);
    return out;
  }
  const ResolvedPlace place = ResolvePlace(filled, InputsOf(&context), PlaceUse::kPath);
  if (!place.ok) {
    out.problem = PlaceProblem(place, PlaceUse::kPath);
    return out;
  }
  out.ok = true;
  out.path = place.path;
  return out;
}

CommandEntry ProviderReturnEntry(const CommandEntry& entry) {
  CommandEntry out = entry;
  if (entry.kind != CommandKind::kProvider) return out;
  switch (entry.provider.action) {
    case ProviderAction::kOpenAddress: break;
    case ProviderAction::kOpen: out.kind = CommandKind::kOpen; break;
    case ProviderAction::kRun: out.kind = CommandKind::kRun; break;
    case ProviderAction::kSteps: out.kind = CommandKind::kSteps; break;
  }
  return out;
}

std::string CommandPlaceProblem(const CommandEntry& entry, const std::vector<CommandEntry>& entries, const CommandContext& context) {
  if (entry.kind == CommandKind::kProvider) {
    std::string problem = WithoutArgumentPrefix(FillRunArguments(entry.provider.argv, StandInTexts(), context).problem);
    if (!problem.empty() || entry.provider.action == ProviderAction::kOpenAddress) return problem;
    return CommandPlaceProblem(ProviderReturnEntry(entry), entries, context);
  }
  if (entry.kind != CommandKind::kSteps) return PlaceProblemOne(entry, context);
  for (const CommandStep& step : entry.steps) {
    std::string problem;
    if (step.kind == StepKind::kOpen && !step.open.path.empty()) {
      problem = FillOpenPath(step.open.path, context).problem;
    } else if (step.kind == StepKind::kRun) {
      problem = WithoutArgumentPrefix(FillRunArguments(step.argv, StandInTexts(), context).problem);
    } else if (step.kind == StepKind::kCommand) {
      const auto named = std::find_if(entries.begin(), entries.end(), [&step](const CommandEntry& one) { return one.id == step.command; });
      if (named != entries.end() && named->kind != CommandKind::kSteps) problem = PlaceProblemOne(*named, context);
    }
    if (!problem.empty()) return problem;
  }
  return std::string();
}

bool CommandRunsProgram(const CommandEntry& entry, const std::vector<CommandEntry>& entries) {
  if (entry.kind == CommandKind::kRun || entry.kind == CommandKind::kProvider) return true;
  if (entry.kind != CommandKind::kSteps) return false;
  for (const CommandStep& step : entry.steps) {
    if (step.kind == StepKind::kRun) return true;
    if (step.kind != StepKind::kCommand) continue;
    const auto named = std::find_if(entries.begin(), entries.end(), [&step](const CommandEntry& one) { return one.id == step.command; });
    if (named != entries.end() && named->kind == CommandKind::kRun) return true;
  }
  return false;
}

bool CommandGivesPageTextToProgram(const CommandEntry& entry, const std::vector<CommandEntry>& entries) {
  if (entry.kind == CommandKind::kProvider) {
    return entry.provider.action != ProviderAction::kOpenAddress && CommandGivesPageTextToProgram(ProviderReturnEntry(entry), entries);
  }
  // A `run` entry's uses_page and uses_title come from its argument list alone.
  const auto uses = [](const CommandEntry& one) { return one.kind == CommandKind::kRun && (one.uses_page || one.uses_title); };
  if (entry.kind != CommandKind::kSteps) return uses(entry);
  // A chain's own flags say what any of its steps uses, an open among them, so its run steps are read one by one.
  for (const CommandStep& step : entry.steps) {
    if (step.kind == StepKind::kRun) {
      for (const std::string& argument : step.argv) {
        for (const PlaceholderUse& use : ScanTemplate(argument, CommandRunAllow()).placeholders) {
          if (use.kind == PlaceholderKind::kUrl || use.kind == PlaceholderKind::kHost || use.kind == PlaceholderKind::kTitle) return true;
        }
      }
    } else if (step.kind == StepKind::kCommand) {
      const auto named = std::find_if(entries.begin(), entries.end(), [&step](const CommandEntry& one) { return one.id == step.command; });
      if (named != entries.end() && uses(*named)) return true;
    }
  }
  return false;
}

std::string FillCommandUrl(std::string_view url_template, std::string_view query, std::string_view page_url, std::string_view host) {
  TemplateValues values;
  values.query = std::string(query);
  values.url = std::string(page_url);
  values.host = std::string(host);
  return FillTemplate(url_template, values);
}

}  // namespace crescent::config
