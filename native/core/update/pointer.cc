// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/update/pointer.h"

#include <algorithm>

#include "native/core/update/json_value.h"
#include "native/core/update/version.h"

namespace crescent::update {

namespace {
constexpr size_t kMaxPointer = 64 * 1024;
constexpr size_t kMaxDownloads = 32;
constexpr std::string_view kTagPrefix = "desktop-v";

// What a release's installer is called on each platform that updates itself.
std::string_view InstallerEnding(std::string_view platform) { return platform == "windows" ? ".exe" : ".dmg"; }
}  // namespace

std::optional<Pointer> ParsePointer(std::string_view text) {
  using json::Value;
  Value root;
  if (text.size() > kMaxPointer || !json::Parse(text, &root) || !root.is_object()) return std::nullopt;
  const Value *schema = root.Get("schemaVersion"), *repository = root.Get("repository"), *release = root.Get("release"), *downloads = root.Get("downloads");
  if (!schema || schema->type != Value::Type::kNumber || schema->number != 1) return std::nullopt;
  if (!repository || !repository->is_string() || repository->string != kRepository) return std::nullopt;
  if (!release || !release->is_object()) return std::nullopt;
  const Value* tag = release->Get("tag");
  if (!tag || !tag->is_string() || tag->string.substr(0, kTagPrefix.size()) != kTagPrefix) return std::nullopt;
  Pointer pointer;
  pointer.tag = tag->string;
  pointer.version = pointer.tag.substr(kTagPrefix.size());
  if (!ParseVersion(pointer.version)) return std::nullopt;
  if (!downloads || !downloads->is_array() || downloads->values.size() > kMaxDownloads) return std::nullopt;
  for (const Value& entry : downloads->values) {
    if (!entry.is_object()) return std::nullopt;
    const Value *target = entry.Get("target"), *name = entry.Get("name");
    if (!target || !target->is_string() || !name || !name->is_string()) return std::nullopt;
    pointer.downloads.push_back({target->string, name->string});
  }
  return pointer;
}

std::string DownloadTarget(std::string_view platform, std::string_view arch) { return std::string(platform) + "-" + std::string(arch); }

std::optional<std::string> FindInstallerName(const Pointer& pointer, std::string_view platform, std::string_view arch) {
  for (const std::string& target : {DownloadTarget(platform, arch), DownloadTarget(platform, "universal")}) {
    for (const Download& download : pointer.downloads) {
      if (download.target != target) continue;
      // The file must be the one the tag's release is named for: nothing else is looked up under that tag.
      if (download.name == "Crescent-Browser-v" + pointer.version + "-" + target + std::string(InstallerEnding(platform))) return download.name;
    }
  }
  return std::nullopt;
}

std::optional<std::string> InstallerArch(std::string_view name) {
  for (const char* platform : {"macos", "windows"}) {
    for (const char* arch : {"arm64", "x64", "universal"}) {
      const std::string ending = "-" + DownloadTarget(platform, arch) + std::string(InstallerEnding(platform));
      if (name.size() > ending.size() && name.substr(name.size() - ending.size()) == ending) return std::string(arch);
    }
  }
  return std::nullopt;
}

std::string ManifestUrl(const Pointer& pointer, std::string_view installer_name) {
  return std::string("https://github.com/") + kRepository + "/releases/download/" + pointer.tag + "/" + std::string(installer_name) + ".update.json";
}

bool IsReleaseAssetUrl(std::string_view url, std::string_view tag) {
  const std::string prefix = std::string("https://github.com/") + kRepository + "/releases/download/" + std::string(tag) + "/";
  if (url.substr(0, prefix.size()) != prefix) return false;
  const std::string_view name = url.substr(prefix.size());
  return !name.empty() && name.find('/') == std::string_view::npos && name.find('?') == std::string_view::npos && name.find("..") == std::string_view::npos;
}

}  // namespace crescent::update
