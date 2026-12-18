// Copyright 2026 Crescent Authors. MIT License.
// The Library's Downloads page filter (Filter, then chips): which downloads its rows keep. Like the Archived Tabs filter, a row of chips with
// none on does not filter, several chips of a row keep a download that matches any of them, and the rows together keep what matches all.
#pragma once
#include <cstddef>
#include <set>
#include <string>
#include <string_view>

namespace crescent {

// The file types of the filter's "File Types" row.
enum class DownloadFileType { kImages, kVideos, kAudio, kDocuments, kArchives };

// The chips that are on.
struct DownloadFilter {
  std::set<std::string> profiles;  // the Profiles' directories (the row is there while more than one Profile has downloads)
  std::set<DownloadFileType> types;
  bool in_progress = false;
  // How many chips are on (the Filter button's number).
  size_t count() const { return profiles.size() + types.size() + (in_progress ? 1 : 0); }
};

namespace download_filter_internal {
inline bool StartsWith(std::string_view text, std::string_view start) { return text.substr(0, start.size()) == start; }
}  // namespace download_filter_internal

// Whether a download of type `mime` (what its file's extension says, not what the server declared; may be empty) with file extension
// `extension` (lower case, no dot) is of `type`. Text, PDF and the usual office and e-book files are documents; an archive is a compressed
// bundle or a disk image, by its type or, for those with no well-known type, by its extension.
inline bool IsDownloadOfType(DownloadFileType type, std::string_view mime, std::string_view extension) {
  using download_filter_internal::StartsWith;
  switch (type) {
    case DownloadFileType::kImages:
      return StartsWith(mime, "image/");
    case DownloadFileType::kVideos:
      return StartsWith(mime, "video/");
    case DownloadFileType::kAudio:
      return StartsWith(mime, "audio/");
    case DownloadFileType::kDocuments:
      return StartsWith(mime, "text/") || mime == "application/pdf" || mime == "application/rtf" || mime == "application/epub+zip" ||
             mime == "application/msword" || StartsWith(mime, "application/vnd.ms-") ||
             StartsWith(mime, "application/vnd.openxmlformats-officedocument.") || StartsWith(mime, "application/vnd.oasis.opendocument.");
    case DownloadFileType::kArchives: {
      static constexpr std::string_view kMimes[] = {
          "application/zip", "application/x-zip-compressed", "application/x-tar", "application/gzip", "application/x-gzip",
          "application/x-bzip", "application/x-bzip2", "application/x-xz", "application/zstd", "application/x-7z-compressed",
          "application/x-rar-compressed", "application/vnd.rar", "application/x-apple-diskimage", "application/x-compressed",
          "application/x-iso9660-image"};
      static constexpr std::string_view kExtensions[] = {"zip", "tar", "gz", "tgz", "bz2", "xz", "zst", "7z", "rar",
                                                         "dmg", "pkg", "iso", "cab", "lz", "lzma"};
      for (std::string_view known : kMimes)
        if (mime == known) return true;
      for (std::string_view known : kExtensions)
        if (extension == known) return true;
      return false;
    }
  }
  return false;
}

// Whether the download of the Profile `profile` (its directory), of type `mime` and `extension` (IsDownloadOfType), `in_progress` or not, stays
// in the list.
inline bool DownloadFilterKeeps(const DownloadFilter& filter, std::string_view profile, std::string_view mime, std::string_view extension,
                                bool in_progress) {
  if (!filter.profiles.empty() && !filter.profiles.contains(std::string(profile))) return false;
  if (!filter.types.empty()) {
    bool any = false;
    for (DownloadFileType type : filter.types) any = any || IsDownloadOfType(type, mime, extension);
    if (!any) return false;
  }
  return !filter.in_progress || in_progress;
}

}  // namespace crescent
