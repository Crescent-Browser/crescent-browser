// Copyright 2026 Crescent Authors. MIT License.
// Templates: see templates.h.
#include "native/core/config/templates.h"

#include "native/core/config/places.h"
#include "native/core/config/secrets.h"

namespace crescent::config {

namespace {

std::string_view CutNul(std::string_view text) {
  const size_t nul = text.find('\0');
  return nul == std::string_view::npos ? text : text.substr(0, nul);
}

const std::optional<std::string>* ValueOf(const TemplateValues& values, PlaceholderKind kind) {
  switch (kind) {
    case PlaceholderKind::kQuery: return &values.query;
    case PlaceholderKind::kUrl: return &values.url;
    case PlaceholderKind::kHost: return &values.host;
    case PlaceholderKind::kTitle: return &values.title;
    case PlaceholderKind::kSpace: return &values.space;
    case PlaceholderKind::kDate: return &values.date;
    case PlaceholderKind::kTime: return &values.time;
    case PlaceholderKind::kValue: return &values.value;
    case PlaceholderKind::kLabel: return &values.label;
    case PlaceholderKind::kHome: return &values.home;
    case PlaceholderKind::kDownloads: return &values.downloads;
    case PlaceholderKind::kDocuments: return &values.documents;
    case PlaceholderKind::kDesktop: return &values.desktop;
    case PlaceholderKind::kName: return &values.name;
    case PlaceholderKind::kSite: return &values.site;
    case PlaceholderKind::kPath:
    case PlaceholderKind::kSecret: return nullptr;
  }
  return nullptr;
}

bool KindAllowed(const TemplateAllow& allowed, PlaceholderKind kind) {
  switch (kind) {
    case PlaceholderKind::kQuery: return allowed.query;
    case PlaceholderKind::kUrl: return allowed.url;
    case PlaceholderKind::kHost: return allowed.host;
    case PlaceholderKind::kTitle: return allowed.title;
    case PlaceholderKind::kSpace: return allowed.space;
    case PlaceholderKind::kDate: return allowed.date;
    case PlaceholderKind::kTime: return allowed.time;
    case PlaceholderKind::kValue: return allowed.value;
    case PlaceholderKind::kLabel: return allowed.label;
    case PlaceholderKind::kPath: return allowed.path;
    case PlaceholderKind::kHome:
    case PlaceholderKind::kDownloads:
    case PlaceholderKind::kDocuments:
    case PlaceholderKind::kDesktop: return allowed.folders;
    case PlaceholderKind::kName: return allowed.name;
    case PlaceholderKind::kSite: return allowed.site;
    case PlaceholderKind::kSecret: return false;
  }
  return false;
}

bool IsPlaceKind(PlaceholderKind kind) {
  return kind == PlaceholderKind::kPath || kind == PlaceholderKind::kHome || kind == PlaceholderKind::kDownloads || kind == PlaceholderKind::kDocuments ||
         kind == PlaceholderKind::kDesktop;
}

// The bytes between "://" and the next "/", "?" or "#", when a scheme is written.
bool BraceInUrlHost(std::string_view text) {
  const size_t scheme = text.find("://");
  if (scheme == std::string_view::npos) return false;
  const size_t host = scheme + 3;
  size_t end = host;
  while (end < text.size()) {
    const char c = text[end];
    if (c == '/' || c == '?' || c == '#') break;
    ++end;
  }
  const std::string_view authority = text.substr(host, end - host);
  return authority.find('{') != std::string_view::npos || authority.find('}') != std::string_view::npos;
}

std::optional<PlaceholderUse> ParsePlaceholder(std::string_view name, size_t begin, size_t end, std::string* problem, TemplateProblemKind* kind) {
  PlaceholderUse use;
  use.begin = begin;
  use.end = end;
  if (name == "query") use.kind = PlaceholderKind::kQuery;
  else if (name == "url") use.kind = PlaceholderKind::kUrl;
  else if (name == "host") use.kind = PlaceholderKind::kHost;
  else if (name == "title") use.kind = PlaceholderKind::kTitle;
  else if (name == "space") use.kind = PlaceholderKind::kSpace;
  else if (name == "date") use.kind = PlaceholderKind::kDate;
  else if (name == "time") use.kind = PlaceholderKind::kTime;
  else if (name == "value") use.kind = PlaceholderKind::kValue;
  else if (name == "label") use.kind = PlaceholderKind::kLabel;
  else if (name == "home") use.kind = PlaceholderKind::kHome;
  else if (name == "downloads") use.kind = PlaceholderKind::kDownloads;
  else if (name == "documents") use.kind = PlaceholderKind::kDocuments;
  else if (name == "desktop") use.kind = PlaceholderKind::kDesktop;
  else if (name == "name") use.kind = PlaceholderKind::kName;
  else if (name == "site") use.kind = PlaceholderKind::kSite;
  else if (name.starts_with("path:")) {
    use.kind = PlaceholderKind::kPath;
    use.name = std::string(name.substr(5));
    if (!IsPlaceName(use.name)) {
      *problem = "{path:" + use.name + "} is not a place name";
      *kind = TemplateProblemKind::kPlaceName;
      return std::nullopt;
    }
  } else if (name.starts_with("secret:")) {
    use.kind = PlaceholderKind::kSecret;
    use.name = std::string(name.substr(7));
    *problem = kSecretTemplateMessage;
    *kind = TemplateProblemKind::kSecret;
    return std::nullopt;
  } else {
    *problem = "{" + std::string(name) + "} is not a placeholder";
    *kind = TemplateProblemKind::kNotAPlaceholder;
    return std::nullopt;
  }
  return use;
}

const std::string* PathText(const TemplateValues& values, std::string_view name) {
  for (const auto& entry : values.paths) {
    if (entry.first == name) return &entry.second;
  }
  return nullptr;
}

}  // namespace

TemplateAllow CommandUrlAllow() {
  TemplateAllow allow;
  allow.query = true;
  allow.url = true;
  allow.host = true;
  allow.url_host = true;
  return allow;
}

TemplateAllow CommandRunAllow() {
  TemplateAllow allow;
  allow.query = true;
  allow.url = true;
  allow.host = true;
  allow.title = true;
  allow.space = true;
  allow.date = true;
  allow.time = true;
  allow.path = true;
  allow.folders = true;
  allow.places_at_start = true;
  return allow;
}

TemplateAllow ProviderRunAllow() {
  TemplateAllow allow;
  allow.query = true;
  return allow;
}

TemplateAllow ProviderOpenAllow() {
  TemplateAllow allow;
  allow.query = true;
  allow.value = true;
  allow.label = true;
  allow.url_host = true;
  return allow;
}

TemplateAllow DownloadNameAllow() {
  TemplateAllow allow;
  allow.name = true;
  allow.date = true;
  allow.time = true;
  allow.site = true;
  allow.host = true;
  return allow;
}

TemplateScan ScanTemplate(std::string_view text, const TemplateAllow& allowed) {
  TemplateScan scan;
  if (allowed.url_host && BraceInUrlHost(text)) {
    scan.problem = "a placeholder cannot sit in the host";
    scan.kind = TemplateProblemKind::kHostBrace;
    return scan;
  }
  size_t pos = 0;
  while (pos < text.size()) {
    const char c = text[pos];
    if (c == '}') {
      scan.problem = "a } with no { before it";
      scan.kind = TemplateProblemKind::kStrayClose;
      return scan;
    }
    if (c != '{') {
      ++pos;
      continue;
    }
    const size_t close = text.find('}', pos + 1);
    if (close == std::string_view::npos) {
      scan.problem = "a { with no } after it";
      scan.kind = TemplateProblemKind::kUnclosed;
      return scan;
    }
    const std::string_view name = text.substr(pos + 1, close - pos - 1);
    std::string problem;
    TemplateProblemKind kind = TemplateProblemKind::kNone;
    std::optional<PlaceholderUse> use = ParsePlaceholder(name, pos, close + 1, &problem, &kind);
    // {name} and {site} belong to a download rule's name. Everywhere else they stay what they were before it: not placeholders.
    if (use && (use->kind == PlaceholderKind::kName || use->kind == PlaceholderKind::kSite) && !KindAllowed(allowed, use->kind)) {
      scan.problem = "{" + std::string(name) + "} is not a placeholder";
      scan.kind = TemplateProblemKind::kNotAPlaceholder;
      scan.name = std::string(name);
      return scan;
    }
    if (!use) {
      scan.problem = std::move(problem);
      scan.kind = kind;
      scan.name = std::string(name);
      return scan;
    }
    if (!KindAllowed(allowed, use->kind)) {
      scan.problem = "{" + std::string(name) + "} is not a placeholder here";
      scan.kind = TemplateProblemKind::kNotHere;
      scan.name = std::string(name);
      return scan;
    }
    if (allowed.places_at_start && IsPlaceKind(use->kind) && use->begin != 0) {
      scan.problem = "a place is only at the start of a path";
      scan.kind = TemplateProblemKind::kPlaceAtStart;
      return scan;
    }
    scan.placeholders.push_back(std::move(*use));
    pos = close + 1;
  }
  return scan;
}

std::string FillTemplate(std::string_view text, const TemplateValues& values) {
  std::string out;
  size_t pos = 0;
  while (pos < text.size()) {
    const size_t open = text.find('{', pos);
    if (open == std::string_view::npos) break;
    const size_t close = text.find('}', open + 1);
    if (close == std::string_view::npos) break;
    out.append(text.substr(pos, open - pos));
    const std::string_view name = text.substr(open + 1, close - open - 1);
    std::string ignored;
    TemplateProblemKind ignored_kind = TemplateProblemKind::kNone;
    const std::optional<PlaceholderUse> use = ParsePlaceholder(name, open, close + 1, &ignored, &ignored_kind);
    bool wrote = false;
    if (use && use->kind == PlaceholderKind::kPath) {
      if (const std::string* path = PathText(values, use->name)) {
        out.append(CutNul(*path));
        wrote = true;
      }
    } else if (use && use->kind != PlaceholderKind::kSecret) {
      if (const std::optional<std::string>* slot = ValueOf(values, use->kind); slot != nullptr && slot->has_value()) {
        out.append(CutNul(**slot));
        wrote = true;
      }
    }
    if (!wrote) out.append(text.substr(open, close - open + 1));
    pos = close + 1;
  }
  out.append(text.substr(pos));
  return out;
}

FilledArgs FillArguments(const std::vector<std::string>& argv, const TemplateValues& values, const TemplateAllow& element_allow, ArgumentLength length) {
  FilledArgs filled;
  if (argv.size() > kMaxTemplateArgs) {
    filled.problem = "has " + std::to_string(argv.size()) + " arguments; at most " + std::to_string(kMaxTemplateArgs) + " are allowed";
    return filled;
  }
  TemplateAllow argv0;
  argv0.path = true;
  argv0.places_at_start = true;
  for (size_t i = 0; i < argv.size(); ++i) {
    const bool first = i == 0;
    const TemplateScan scan = ScanTemplate(argv[i], first ? argv0 : element_allow);
    if (!scan.problem.empty()) {
      const bool brace = scan.kind == TemplateProblemKind::kUnclosed || scan.kind == TemplateProblemKind::kStrayClose;
      const bool path_name = scan.kind == TemplateProblemKind::kPlaceName;
      if (first && !brace && !path_name && scan.kind != TemplateProblemKind::kSecret) {
        filled.problem = kArgv0PlaceholderMessage;
      } else {
        filled.problem = scan.problem;
        filled.kind = scan.kind;
        filled.name = scan.name;
      }
      return filled;
    }
    if (first) {
      for (const PlaceholderUse& use : scan.placeholders) {
        if (use.kind != PlaceholderKind::kPath || use.begin != 0) {
          filled.problem = kArgv0PlaceholderMessage;
          return filled;
        }
      }
    }
    const std::string arg = FillTemplate(argv[i], values);
    size_t counted = arg.size();
    if (length == ArgumentLength::kLiteral) {
      counted = argv[i].size();
      for (const PlaceholderUse& use : scan.placeholders) counted -= use.end - use.begin;
    }
    if (counted > kMaxTemplateArgBytes) {
      filled.problem = "an argument is longer than " + std::to_string(kMaxTemplateArgBytes) + " bytes";
      return filled;
    }
    filled.args.push_back(arg);
  }
  filled.ok = true;
  return filled;
}

}  // namespace crescent::config
