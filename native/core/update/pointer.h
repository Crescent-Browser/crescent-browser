// Copyright 2026 Crescent Authors. MIT License.
// The release pointer (https://crescentbrowser.com/releases.json) is only how the browser finds the newest desktop release. It is not trusted
// for anything but that: the manifest it leads to is fetched from GitHub's release assets under the tag and is checked by manifest.h. A pointer
// that is not exactly what the website writes means "no update". C++20, standard library only.
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace crescent::update {

inline constexpr char kRepository[] = "Crescent-Browser/crescent-browser";
inline constexpr char kPointerUrl[] = "https://crescentbrowser.com/releases.json";

struct Download {
  std::string target;  // "macos-arm64"
  std::string name;    // "Crescent-Browser-v0.1.1-macos-arm64.dmg"
};
struct Pointer {
  std::string tag;      // "desktop-v0.1.1"
  std::string version;  // "0.1.1": the number of the tag
  std::vector<Download> downloads;
};

// The pointer as the website writes it (schemaVersion 1; repository exactly kRepository; release.tag matching ^desktop-v\d+\.\d+\.\d+$ with
// the manifest's version number rules; each download an object with a string target and name). Unknown members are ignored, so a later pointer
// may add some. Nothing for anything else, and for a document over 64 KiB.
std::optional<Pointer> ParsePointer(std::string_view json);

// "macos-arm64", "macos-x64", "macos-universal" or "windows-x64" for a manifest platform and arch.
std::string DownloadTarget(std::string_view platform, std::string_view arch);

// The installer's file name in the pointer for `target` (or for the universal installer of the same platform when `target` has none): it is the
// one the tag's release must carry, "Crescent-Browser-v<version>-<target>.dmg" (".exe" on Windows). Nothing when the pointer has no such download.
std::optional<std::string> FindInstallerName(const Pointer& pointer, std::string_view platform, std::string_view arch);

// The arch a manifest for this installer carries: "arm64", "x64" or "universal" from the name's "-macos-<arch>.dmg" or "-windows-<arch>.exe" ending; nothing for any other name.
std::optional<std::string> InstallerArch(std::string_view installer_name);

// https://github.com/Crescent-Browser/crescent-browser/releases/download/<tag>/<installer>.update.json
std::string ManifestUrl(const Pointer& pointer, std::string_view installer_name);

// Whether a manifest's installer URL is where GitHub serves this release's installer: https://github.com/<repository>/releases/download/<tag>/<name>.
// (The signed manifest is the authority; this keeps a future manifest from sending the download to any other host without a browser update.)
bool IsReleaseAssetUrl(std::string_view url, std::string_view tag);

}  // namespace crescent::update
