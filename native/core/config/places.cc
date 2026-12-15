// Copyright 2026 Crescent Authors. MIT License.
// Named places: see places.h.
#include "native/core/config/places.h"

#include <optional>
#include <string>

#include "native/core/config/templates.h"

namespace crescent::config {

namespace {

char Sep(Os os) { return os == Os::kWindows ? '\\' : '/'; }

bool IsSep(Os os, char c) { return c == '/' || (os == Os::kWindows && c == '\\'); }

bool IsLetter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

bool Blank(std::string_view text) {
  for (const char c : text) {
    if (c != ' ' && c != '\t' && c != '\n' && c != '\r') return false;
  }
  return true;
}

bool HasNul(std::string_view text) { return text.find('\0') != std::string_view::npos; }

std::string TrimTrailing(Os os, std::string path) {
  size_t min_size = 1;
  if (os == Os::kWindows && path.size() >= 3 && IsLetter(path[0]) && path[1] == ':') min_size = 3;
  while (path.size() > min_size && IsSep(os, path.back())) path.pop_back();
  return path;
}

// A segment that is exactly "..". On Windows both separators count; elsewhere a backslash is just a character.
bool HasDotDot(Os os, std::string_view path) {
  size_t i = 0;
  while (i < path.size()) {
    size_t j = i;
    while (j < path.size() && !IsSep(os, path[j])) ++j;
    if (path.substr(i, j - i) == "..") return true;
    if (j >= path.size()) break;
    i = j + 1;
  }
  return false;
}

// The header's path uses the platform's separator. A base written with the other one (C:/Work) would otherwise join as C:/Work\2026.
std::string PlatformSeparators(Os os, std::string path) {
  if (os != Os::kWindows) return path;
  for (char& c : path) {
    if (c == '/') c = '\\';
  }
  return path;
}

std::string JoinPath(Os os, std::string base, std::string_view tail) {
  base = PlatformSeparators(os, std::move(base));
  base = TrimTrailing(os, std::move(base));
  size_t start = 0;
  while (start < tail.size() && IsSep(os, tail[start])) ++start;
  const std::string_view rest = tail.substr(start);
  if (rest.empty()) return base;
  if (base.empty() || !IsSep(os, base.back())) base.push_back(Sep(os));
  for (const char c : rest) base.push_back(IsSep(os, c) ? Sep(os) : c);
  return base;
}

const std::string* FindPlace(const PlaceInputs& inputs, std::string_view name) {
  for (const auto& entry : inputs.paths) {
    if (entry.first == name) return &entry.second;
  }
  return nullptr;
}

const std::string* FolderWord(const PlaceInputs& inputs, std::string_view word) {
  if (word == "home") return &inputs.home;
  if (word == "downloads") return &inputs.downloads;
  if (word == "documents") return &inputs.documents;
  if (word == "desktop") return &inputs.desktop;
  return nullptr;
}

ResolvedPlace Fail(PlaceReason reason, std::string message = {}) {
  ResolvedPlace out;
  out.reason = reason;
  out.message = std::move(message);
  if (reason == PlaceReason::kUnknownName) {
    out.inert = true;
    out.inert_code = kInertNoPath;
  }
  return out;
}

ResolvedPlace OkPath(Os os, std::string path, bool local_only) {
  ResolvedPlace out;
  out.ok = true;
  out.path = PlatformSeparators(os, std::move(path));
  out.reason = PlaceReason::kNone;
  out.local_only = local_only;
  return out;
}

// A value from local/paths.toml, or a ~/ form: absolute, or ~/ under home.
ResolvedPlace ExpandStored(Os os, std::string_view value, const std::string& home) {
  if (HasDotDot(os, value)) return Fail(PlaceReason::kDotDot);
  if (value.starts_with("~/")) {
    if (!IsAbsolutePath(os, home)) return Fail(PlaceReason::kNotAbsolute);
    std::string joined = JoinPath(os, home, value.substr(2));
    if (HasDotDot(os, joined)) return Fail(PlaceReason::kDotDot);
    return OkPath(os, std::move(joined), false);
  }
  if (!IsAbsolutePath(os, value)) return Fail(PlaceReason::kNotAbsolute);
  std::string path = TrimTrailing(os, std::string(value));
  if (HasDotDot(os, path)) return Fail(PlaceReason::kDotDot);
  return OkPath(os, std::move(path), false);
}

ResolvedPlace WithSuffix(Os os, ResolvedPlace base, std::string_view suffix) {
  if (!base.ok) return base;
  if (HasDotDot(os, suffix)) return Fail(PlaceReason::kDotDot);
  if (suffix.find('{') != std::string_view::npos || suffix.find('}') != std::string_view::npos) return Fail(PlaceReason::kNotAbsolute);
  base.path = JoinPath(os, std::move(base.path), suffix);
  if (HasDotDot(os, base.path)) return Fail(PlaceReason::kDotDot);
  return base;
}

// "{word}" or "{word}/rest", or "{path:name}" or "{path:name}/rest". npos when it is not that shape.
struct BraceForm {
  std::string_view inside;
  std::string_view suffix;
};

std::optional<BraceForm> LeadingBrace(std::string_view text) {
  if (text.empty() || text.front() != '{') return std::nullopt;
  const size_t close = text.find('}');
  if (close == std::string_view::npos) return std::nullopt;
  BraceForm form;
  form.inside = text.substr(1, close - 1);
  form.suffix = text.substr(close + 1);
  if (!form.suffix.empty() && form.suffix.front() != '/') return std::nullopt;
  return form;
}

std::string ChooseFolder(std::string_view name) {
  std::string message = "choose a folder for `";
  message.append(name);
  message.append("` on this computer");
  return message;
}

struct WarnList {
  std::vector<std::string>* lines;
  size_t* more;
  void Add(std::string line) {
    if (lines->size() < kMaxPlaceWarnings) lines->push_back(std::move(line));
    else ++*more;
  }
};

}  // namespace

const char* PlaceReasonName(PlaceReason reason) {
  switch (reason) {
    case PlaceReason::kNone: return "";
    case PlaceReason::kUnknownName: return "unknown_name";
    case PlaceReason::kNotAbsolute: return "not_absolute";
    case PlaceReason::kDotDot: return "dot_dot";
    case PlaceReason::kEmpty: return "empty";
  }
  return "";
}

bool IsScriptsPath(std::string_view text) {
  constexpr std::string_view kPrefix = "scripts/";
  if (!text.starts_with(kPrefix)) return false;
  const std::string_view name = text.substr(kPrefix.size());
  if (name.empty() || name == "." || name == "..") return false;
  if (name.find('/') != std::string_view::npos || name.find('\\') != std::string_view::npos) return false;
  if (name.find('\0') != std::string_view::npos) return false;
  return true;
}

ResolvedPlace ResolvePlace(std::string_view text, const PlaceInputs& inputs, PlaceUse use) {
  if (Blank(text)) return Fail(PlaceReason::kEmpty);
  if (HasNul(text)) return Fail(PlaceReason::kNotAbsolute);
  if (HasDotDot(inputs.os, text)) return Fail(PlaceReason::kDotDot);

  if (const std::optional<BraceForm> form = LeadingBrace(text)) {
    if (form->inside.starts_with("path:")) {
      const std::string_view name = form->inside.substr(5);
      if (!IsPlaceName(name)) return Fail(PlaceReason::kUnknownName, ChooseFolder(name));
      const std::string* value = FindPlace(inputs, name);
      if (value == nullptr) return Fail(PlaceReason::kUnknownName, ChooseFolder(name));
      return WithSuffix(inputs.os, ExpandStored(inputs.os, *value, inputs.home), form->suffix);
    }
    if (const std::string* folder = FolderWord(inputs, form->inside)) {
      if (!IsAbsolutePath(inputs.os, *folder)) return Fail(PlaceReason::kNotAbsolute);
      ResolvedPlace base = OkPath(inputs.os, TrimTrailing(inputs.os, *folder), false);
      if (HasDotDot(inputs.os, base.path)) return Fail(PlaceReason::kDotDot);
      return WithSuffix(inputs.os, std::move(base), form->suffix);
    }
    return Fail(PlaceReason::kNotAbsolute);
  }

  if (text.starts_with("~/")) {
    return ExpandStored(inputs.os, text, inputs.home);
  }

  if (use == PlaceUse::kProgram && IsScriptsPath(text)) {
    if (!IsAbsolutePath(inputs.os, inputs.config_folder)) return Fail(PlaceReason::kNotAbsolute);
    const std::string_view name = text.substr(std::string_view("scripts/").size());
    return OkPath(inputs.os, JoinPath(inputs.os, JoinPath(inputs.os, inputs.config_folder, "scripts"), name), false);
  }

  if (IsAbsolutePath(inputs.os, text)) {
    return OkPath(inputs.os, TrimTrailing(inputs.os, std::string(text)), true);
  }

  if (use == PlaceUse::kProgram && text.find('/') == std::string_view::npos && text.find('\\') == std::string_view::npos && text.find('{') == std::string_view::npos) {
    return Fail(PlaceReason::kNotAbsolute, kBareProgramMessage);
  }
  return Fail(PlaceReason::kNotAbsolute);
}

PathsResolved ResolvePaths(const Value& root, Os os) {
  PathsResolved result;
  WarnList warn{&result.warnings, &result.more_warnings};
  if (!root.IsTable()) {
    warn.Add("paths.toml must be a table");
    return result;
  }
  for (size_t i = 0; i < root.size(); ++i) {
    if (root.key(i) != "paths") warn.Add("unknown key \"" + root.key(i) + "\"; paths.toml has [paths] only");
  }
  const Value* paths = root.Find("paths");
  if (paths == nullptr) return result;
  if (!paths->IsTable()) {
    warn.Add("paths must be a table");
    return result;
  }

  size_t kept = 0;
  size_t extra = 0;
  for (size_t i = 0; i < paths->size(); ++i) {
    const std::string& key = paths->key(i);
    const std::string label = "paths." + key;
    if (!IsPlaceName(key)) {
      warn.Add(label + ": \"" + key + "\" is not a name; use lowercase letters, digits, - and _, starting with a letter or digit, at most " +
               std::to_string(kMaxPlaceNameBytes) + " bytes");
      continue;
    }
    const Value& value = paths->item(i);
    if (!value.IsString()) {
      warn.Add(label + ": must be text");
      continue;
    }
    const std::string& written = value.string_value();
    if (written.empty()) {
      warn.Add(label + ": is empty");
      continue;
    }
    if (HasNul(written)) {
      warn.Add(label + ": a path cannot hold a NUL byte");
      continue;
    }
    if (HasDotDot(os, written)) {
      warn.Add(label + ": a path cannot contain ..");
      continue;
    }
    const bool tilde = written.starts_with("~/");
    if (!tilde && !IsAbsolutePath(os, written)) {
      warn.Add(label + ": must be an absolute path or start with ~/");
      continue;
    }
    if (kept >= kMaxPlaces) {
      ++extra;
      continue;
    }
    result.paths.emplace_back(key, written);
    ++kept;
  }
  if (extra > 0) {
    warn.Add("paths.toml has " + std::to_string(kept + extra) + " names; at most " + std::to_string(kMaxPlaces) + " are used");
  }
  return result;
}

}  // namespace crescent::config
