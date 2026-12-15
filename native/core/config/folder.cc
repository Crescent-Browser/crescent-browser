// Copyright 2026 Crescent Authors. MIT License.
// Where the config folder is (see loader.h).
#include "native/core/config/loader.h"

namespace crescent::config {

namespace {

char Separator(Os os) { return os == Os::kWindows ? '\\' : '/'; }

bool IsSeparator(Os os, char c) { return c == '/' || (os == Os::kWindows && c == '\\'); }

bool IsAsciiLetter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

// Trailing separators come off, but a root ("/", "C:\") stays as it is.
std::string TrimTrailingSeparators(Os os, std::string path) {
  size_t min_size = 1;
  if (os == Os::kWindows && path.size() >= 3 && IsAsciiLetter(path[0]) && path[1] == ':') min_size = 3;
  while (path.size() > min_size && IsSeparator(os, path.back())) path.pop_back();
  return path;
}

std::string Join(Os os, const std::string& base, std::string_view tail) {
  std::string out = TrimTrailingSeparators(os, base);
  if (out.empty() || !IsSeparator(os, out.back())) out.push_back(Separator(os));
  out.append(tail);
  return out;
}

// For $XDG_CONFIG_HOME, $HOME and %APPDATA%: an empty value counts as not set (as the XDG specification says). The two overrides are not read this way: a
// present-but-empty override is a mistake, and it is refused (see ResolveConfigFolder).
bool Set(const std::optional<std::string>& value) { return value.has_value() && !value->empty(); }

// "/" and a drive root such as "C:\\" (the argument has its trailing separators trimmed already, but a root keeps its own).
bool IsFilesystemRoot(Os os, const std::string& path) {
  if (path.size() == 1 && IsSeparator(os, path[0])) return true;
  return os == Os::kWindows && path.size() == 3 && IsAsciiLetter(path[0]) && path[1] == ':' && IsSeparator(os, path[2]);
}

bool HasNul(const std::string& s) { return s.find('\0') != std::string::npos; }

// A folder somebody asked for by name. False: it was not given at all. True: `result` holds it, or why it is refused.
bool ReadOverride(Os os, const std::optional<std::string>& value, const std::optional<std::string>& home, const char* what, FolderResult* result) {
  if (!value.has_value()) return false;  // not given at all: the next source
  if (value->empty()) {
    // "--crescent-config-dir=" or CRESCENT_CONFIG_DIR="": somebody asked for a folder and the folder got lost on the way. Never the real one.
    result->error = std::string(what) + " is empty; it must be an absolute path";
    return true;
  }
  if (HasNul(*value) || !IsAbsolutePath(os, *value)) {
    result->error = std::string(what) + " must be an absolute path";
    return true;
  }
  const std::string trimmed = TrimTrailingSeparators(os, *value);
  // The folder is watched recursively and its files are read and written: the root of the disk or the whole home folder is never what a test copy means.
  if (IsFilesystemRoot(os, trimmed)) {
    result->error = std::string(what) + " must not be the root of the file system";
    return true;
  }
  if (os != Os::kWindows && Set(home) && !HasNul(*home) && IsAbsolutePath(os, *home) && trimmed == TrimTrailingSeparators(os, *home)) {
    result->error = std::string(what) + " must not be your home folder";
    return true;
  }
  result->ok = true;
  result->path = trimmed;
  return true;
}

}  // namespace

bool IsAbsolutePath(Os os, std::string_view path) {
  if (path.empty()) return false;
  if (os != Os::kWindows) return path[0] == '/';
  if (path.size() >= 3 && IsAsciiLetter(path[0]) && path[1] == ':' && IsSeparator(os, path[2])) return true;
  // \\server\share (and \\?\ paths); "\foo" and "C:foo" are relative to something, so they are not absolute.
  return path.size() >= 3 && path[0] == '\\' && path[1] == '\\';
}

FolderResult ResolveConfigFolder(const FolderInputs& in) {
  FolderResult result;
  const Os os = in.os;
  auto override_from = [&](const std::optional<std::string>& value, FolderSource source, const char* what) -> bool {
    if (!ReadOverride(os, value, in.home, what, &result)) return false;
    result.source = source;
    return true;
  };
  if (override_from(in.switch_dir, FolderSource::kSwitch, "--crescent-config-dir")) return result;
  if (override_from(in.env_dir, FolderSource::kEnvironment, "CRESCENT_CONFIG_DIR")) return result;

  if (os == Os::kWindows) {
    result.source = FolderSource::kAppData;
    if (!Set(in.appdata) || HasNul(*in.appdata) || !IsAbsolutePath(os, *in.appdata)) {
      result.error = "%APPDATA% is not set to an absolute path";
      return result;
    }
    result.ok = true;
    result.path = Join(os, Join(os, *in.appdata, "Crescent"), "config");
    return result;
  }
  if (Set(in.xdg_config_home) && !HasNul(*in.xdg_config_home) && IsAbsolutePath(os, *in.xdg_config_home)) {
    result.ok = true;
    result.source = FolderSource::kXdgConfigHome;
    result.path = Join(os, *in.xdg_config_home, "crescent");
    return result;
  }
  result.source = FolderSource::kHome;
  if (!Set(in.home) || HasNul(*in.home) || !IsAbsolutePath(os, *in.home)) {
    result.error = "$HOME is not set to an absolute path";
    return result;
  }
  result.ok = true;
  result.path = Join(os, Join(os, *in.home, ".config"), "crescent");
  return result;
}

FolderResult ResolveOmarchyFolder(const OmarchyInputs& in) {
  FolderResult result;
  const Os os = in.os;
  if (ReadOverride(os, in.switch_dir, in.home, "--omarchy-state-dir", &result)) {
    result.source = FolderSource::kSwitch;
    return result;
  }
  if (os == Os::kWindows) {
    result.error = "Omarchy is not on Windows";
    return result;
  }
  if (Set(in.xdg_state_home) && !HasNul(*in.xdg_state_home) && IsAbsolutePath(os, *in.xdg_state_home)) {
    result.ok = true;
    result.source = FolderSource::kEnvironment;
    result.path = Join(os, *in.xdg_state_home, "omarchy");
    return result;
  }
  result.source = FolderSource::kHome;
  if (!Set(in.home) || HasNul(*in.home) || !IsAbsolutePath(os, *in.home)) {
    result.error = "$HOME is not set to an absolute path";
    return result;
  }
  result.ok = true;
  result.path = Join(os, Join(os, Join(os, *in.home, ".local"), "state"), "omarchy");
  return result;
}

FileFormat FormatOfFile(std::string_view name) {
  constexpr std::string_view kSuffix = ".jsonc";
  return name.size() > kSuffix.size() && name.substr(name.size() - kSuffix.size()) == kSuffix ? FileFormat::kJsonc : FileFormat::kToml;
}

bool IsWritableFormat(std::string_view name) { return FormatOfFile(name) == FileFormat::kToml; }

bool IsKnownFile(std::string_view name) {
  for (const char* known : kKnownFiles) {
    if (name == known) return true;
  }
  return false;
}

}  // namespace crescent::config
