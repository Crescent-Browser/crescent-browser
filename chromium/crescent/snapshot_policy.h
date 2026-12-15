// Copyright 2026 Crescent Authors. MIT License.
// Snapshots on the desktop (docs/page-snapshots.md): the rules, pure so that snapshot_policy_smoke checks them without a browser. The writer and the
// extractor are native/core/snapshot; taking one is crescent/snapshot_capture.cc, keeping them crescent/snapshot_store.cc, showing them
// crescent/snapshot_ui.cc.
#ifndef CRESCENT_SNAPSHOT_POLICY_H_
#define CRESCENT_SNAPSHOT_POLICY_H_

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "base/json/json_reader.h"
#include "crescent/url_display.h"
#include "base/json/json_writer.h"
#include "base/strings/escape.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/strings/stringprintf.h"
#include "base/time/time.h"
#include "base/values.h"
#include "url/gurl.h"

namespace crescent {

// The viewer (chrome://, draws the snapshot bar) and the file it frames (chrome-untrusted://, served with no script and no network).
inline constexpr char kSnapshotViewerHost[] = "crescent-snapshot-viewer";
inline constexpr char kSnapshotViewerURL[] = "chrome://crescent-snapshot-viewer/";
inline constexpr char kSnapshotFileHost[] = "crescent-snapshot";
inline constexpr char kSnapshotFileURL[] = "chrome-untrusted://crescent-snapshot/";

// The Profile's folder of snapshot files and their index.
inline constexpr char kSnapshotFolderName[] = "Crescent Snapshots";
inline constexpr char kSnapshotIndexName[] = "index.json";

// Settings › Advanced › Snapshots: the space for snapshots, in GB (0: no limit), and the last "Save as" choice.
inline constexpr char kSnapshotLimitPref[] = "crescent.snapshots.limit_gb";
inline constexpr char kSnapshotModePref[] = "crescent.snapshots.mode";
inline constexpr int kDefaultSnapshotLimitGb = 20;
inline constexpr std::array<int, 6> kSnapshotLimitChoices = {5, 10, 20, 50, 100, 0};
// A PDF is read only up to these (docs/page-snapshots.md, section 2); the reader keeps the same limits (crescent/snapshot_pdf_reader.h).
inline constexpr size_t kSnapshotPdfLimitBytes = 200u * 1024 * 1024;
inline constexpr uint32_t kSnapshotPdfLimitPages = 1000;

// What the browser takes back from the PDF reader, which parses untrusted files in a process of its own: checked before anything is copied.
// The reader writes at most a cover (600 wide) and 8 page pictures, or 10 scanned pages (1000 wide), each at most 2400 tall, named "cover" or
// "p<page>" for a page of the first 50.
inline constexpr size_t kSnapshotPdfReplyJsonBytes = 16u * 1024 * 1024;
inline constexpr size_t kSnapshotPdfReplyImages = 11;
inline bool SnapshotPdfReplyImageFits(std::string_view id, int width, int height) {
  if (width < 1 || height < 1 || width > 1000 || height > 2400) return false;
  if (id == "cover") return width <= 600;
  if (id.size() < 2 || id.size() > 3 || id[0] != 'p' || id[1] == '0') return false;
  int page = 0;
  for (char c : id.substr(1)) {
    if (c < '0' || c > '9') return false;
    page = page * 10 + (c - '0');
  }
  return page <= 50;
}
// Whatever the limit, the store keeps this much of the disk free.
inline constexpr int64_t kSnapshotDiskFloorBytes = int64_t{5} * 1000 * 1000 * 1000;

inline bool IsSnapshotLimitChoice(int gb) {
  for (int choice : kSnapshotLimitChoices)
    if (choice == gb) return true;
  return false;
}

inline int64_t SnapshotLimitBytes(int gb) { return gb <= 0 ? -1 : int64_t{gb} * 1000 * 1000 * 1000; }

// An id: 32 lower-case hex digits (128 random bits). It names the file and the viewer's address.
inline bool IsSnapshotId(std::string_view id) {
  if (id.size() != 32) return false;
  for (char c : id)
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  return true;
}

// A live page's address as Crescent keeps and opens it: without a user name or password, which earlier builds could store.
inline GURL SnapshotAddress(const GURL& url) {
  return url.SchemeIsHTTPOrHTTPS() ? WithoutUserInfo(url) : url;
}

inline GURL SnapshotViewerURL(std::string_view id) { return GURL(std::string(kSnapshotViewerURL) + std::string(id)); }
// A snapshot tab's address also carries its live page (?live=…), so the tab can open it even when the file is gone (deleted, or not on this Mac yet).
inline GURL SnapshotViewerURL(std::string_view id, const GURL& live) {
  if (!live.SchemeIsHTTPOrHTTPS()) return SnapshotViewerURL(id);
  return GURL(std::string(kSnapshotViewerURL) + std::string(id) + "?live=" +
              base::EscapeQueryParamValue(SnapshotAddress(live).spec(), /*use_plus=*/false));
}
inline GURL SnapshotFileURL(std::string_view id) { return GURL(std::string(kSnapshotFileURL) + std::string(id)); }

// The id a viewer address shows, or nothing for any other address.
inline std::optional<std::string> SnapshotIdOf(const GURL& url) {
  if (!url.is_valid() || !url.SchemeIs("chrome") || url.host() != kSnapshotViewerHost) return std::nullopt;
  std::string_view path = url.path();
  if (!path.empty() && path[0] == '/') path.remove_prefix(1);
  if (!IsSnapshotId(path)) return std::nullopt;
  return std::string(path);
}
inline bool IsSnapshotURL(const GURL& url) { return SnapshotIdOf(url).has_value(); }

// The ids of the snapshots that addresses show (the pins, tabs and windows of a Profile or of a Space, the pins it keeps, its pending imported pins): the viewer address, with or without its live page.
// Each snapshot once. A Space that holds one cannot be moved to another Profile (profile_delete_policy.h: MayMoveSpaces).
inline std::set<std::string> SnapshotIdsShownBy(const std::vector<std::string>& addresses) {
  std::set<std::string> shown;
  for (const std::string& address : addresses) {
    if (const std::optional<std::string> id = SnapshotIdOf(GURL(address))) shown.insert(*id);
  }
  return shown;
}

// The live page a viewer address carries, when it is an http(s) address.
inline GURL SnapshotLiveURLOf(const GURL& url) {
  if (!SnapshotIdOf(url) || !url.has_query()) return GURL();
  for (std::string_view part : base::SplitStringPiece(url.query(), "&", base::KEEP_WHITESPACE, base::SPLIT_WANT_NONEMPTY)) {
    if (!part.starts_with("live=")) continue;
    const GURL live(base::UnescapeURLComponent(part.substr(5), base::UnescapeRule::URL_SPECIAL_CHARS_EXCEPT_PATH_SEPARATORS |
                                                                    base::UnescapeRule::PATH_SEPARATORS));
    return live.SchemeIsHTTPOrHTTPS() ? SnapshotAddress(live) : GURL();
  }
  return GURL();
}

// The path a data source is asked for ("<id>", "<id>?x", "viewer.js") as an id, when it is one.
inline std::optional<std::string> SnapshotIdOfPath(std::string_view path) {
  path = path.substr(0, path.find_first_of("?#"));
  if (!IsSnapshotId(path)) return std::nullopt;
  return std::string(path);
}

// ---- Which pages can be taken (the instant check; the extractor makes the rest) ----

struct SnapshotPageState {
  GURL url;
  std::string mime_type;   // the main frame's contents type
  bool off_the_record = false;
  bool loading = false;    // the main frame has not finished loading
  bool error_page = false;
  bool crashed = false;
  bool screenshots_disabled = false;  // by policy, as for captures
};

// Empty when the page can be taken; otherwise why not, in the words the menu and toast show.
inline std::u16string SnapshotRefusal(const SnapshotPageState& page) {
  if (page.off_the_record) return u"Snapshots aren't kept for private windows.";
  if (page.screenshots_disabled) return u"Your organization doesn't allow snapshots.";
  if (page.url.SchemeIsFile()) return u"Local files can't be saved yet.";
  if (!page.url.SchemeIsHTTPOrHTTPS()) return IsSnapshotURL(page.url) ? u"This is a snapshot already." : u"Browser pages can't be saved.";
  if (page.crashed || page.error_page) return u"This page didn't load.";
  if (page.loading) return u"Wait for the page to finish loading.";
  const std::string& mime = page.mime_type;
  if (mime.starts_with("video/") || mime.starts_with("audio/")) return u"Video and audio files are too big to save.";
  if (mime == "image/svg+xml") return u"Drawings can't be saved yet.";  // an SVG document is a page of its own, with scripts
  if (mime == "application/rss+xml" || mime == "application/atom+xml") return u"A feed, not a page.";
  if (!mime.empty() && mime != "text/html" && mime != "application/xhtml+xml" && mime != "text/plain" && mime != "application/json" &&
      mime != "text/xml" && mime != "application/xml" && mime != "application/pdf" && !mime.starts_with("image/"))
    return u"This is a download, not a page.";
  return u"";
}

// The extractor's refusal codes (native/core/snapshot/README.md) in the app's words.
inline std::u16string SnapshotRefusalText(std::string_view code) {
  if (code == "game") return u"Games and Flash can't be saved.";
  if (code == "map") return u"Maps can't be saved.";
  if (code == "app") return u"This is an app, not a page, so it can't be saved.";
  if (code == "feed") return u"This is a feed. Open one post to save it.";
  if (code == "changing") return u"This page keeps changing, so it can't be saved.";
  if (code == "video") return u"This page is mostly video.";
  if (code == "empty") return u"There's nothing on this page to save.";
  if (code == "no-article") return u"No article found on this page.";
  if (code == "scheme") return u"Browser pages can't be saved.";
  if (code == "pdf-large") return u"This PDF is too large to save a small copy of.";
  // Also a PDF opened with its password: the viewer gives out its bytes still locked, and the password stays with the viewer.
  if (code == "pdf-locked") return u"PDFs with a password can't be saved yet.";
  if (code == "pdf-slow") return u"This PDF took too long to read.";
  if (code == "pdf-scanned") return u"This scanned PDF is too long to save.";
  if (code == "image-large") return u"This picture is too large to save a small copy of.";
  return u"This page couldn't be read.";
}

// The writer's refusals (Result::error).
inline std::u16string SnapshotWriteErrorText(std::string_view error) {
  if (error == "NO_CONTENT") return u"There's nothing on this page to save.";
  if (error == "TOO_LARGE") return u"This page is too large to save a small copy of.";
  return u"This page couldn't be saved.";
}

// ---- Pictures in memory ----

// A page's pictures are held decoded, four bytes a pixel, until the file is written: each only as large as the writer
// takes it (at most this wide), all together at most kSnapshotHeldPixels. One too large for the writer (more than
// kSnapshotSourcePixels as captured) is never decoded. What doesn't fit is left out, and the copy says so.
inline constexpr int kSnapshotPictureWidth = 1000;
inline constexpr int64_t kSnapshotSourcePixels = 50'000'000;
inline constexpr int64_t kSnapshotHeldPixels = 100'000'000;
// The captures as they arrive (base64 PNG), before any is decoded.
inline constexpr size_t kSnapshotCaptureTextBytes = 256u * 1024 * 1024;

struct SnapshotPictureSize {
  int width = 0;
  int height = 0;
};

// A PNG's size from its header, read before anything is decoded.
inline std::optional<SnapshotPictureSize> SnapshotPngSize(std::string_view png) {
  if (png.size() < 24 || png.substr(0, 8) != std::string_view("\x89PNG\r\n\x1a\n", 8) || png.substr(12, 4) != "IHDR") return std::nullopt;
  auto number = [&](size_t at) {
    uint32_t value = 0;
    for (size_t i = at; i < at + 4; ++i) value = value << 8 | static_cast<uint8_t>(png[i]);
    return value;
  };
  const uint32_t width = number(16), height = number(20);
  if (width < 1 || height < 1 || width > 0x7FFFFFFF || height > 0x7FFFFFFF) return std::nullopt;
  return SnapshotPictureSize{static_cast<int>(width), static_cast<int>(height)};
}

class SnapshotPictureBudget {
 public:
  // The size to hold a captured picture at, its pixels now spoken for; nothing when it is too large or doesn't fit.
  std::optional<SnapshotPictureSize> Take(SnapshotPictureSize source) {
    if (source.width < 1 || source.height < 1 || int64_t{source.width} * source.height > kSnapshotSourcePixels) return std::nullopt;
    SnapshotPictureSize held = source;
    if (source.width > kSnapshotPictureWidth) {
      held.width = kSnapshotPictureWidth;
      held.height = static_cast<int>(std::max<int64_t>(1, (int64_t{source.height} * held.width + source.width / 2) / source.width));
    }
    const int64_t pixels = int64_t{held.width} * held.height;
    if (pixels > kSnapshotHeldPixels - held_) return std::nullopt;
    held_ += pixels;
    return held;
  }

 private:
  int64_t held_ = 0;
};

// ---- Space ----

enum class SnapshotSpace { kFits, kOverLimit, kDiskLow, kDiskUnknown };

// A new file of `bytes` next to `used` bytes: within the limit (-1: none), and leaving the disk floor free. When the disk's free space can't be read
// (-1), nothing is kept: the floor can't be promised.
inline SnapshotSpace SnapshotFits(int64_t used, int64_t bytes, int64_t limit, int64_t disk_free) {
  if (limit >= 0 && used + bytes > limit) return SnapshotSpace::kOverLimit;
  if (disk_free < 0) return SnapshotSpace::kDiskUnknown;
  if (disk_free - bytes < kSnapshotDiskFloorBytes) return SnapshotSpace::kDiskLow;
  return SnapshotSpace::kFits;
}

inline std::u16string SnapshotSpaceText(SnapshotSpace space) {
  switch (space) {
    case SnapshotSpace::kFits:
      return u"";
    case SnapshotSpace::kOverLimit:
      return u"Snapshot storage is full. Make room in Settings › Advanced › Snapshots.";
    case SnapshotSpace::kDiskLow:
      return u"Your disk is almost full, so the snapshot wasn't kept.";
    case SnapshotSpace::kDiskUnknown:
      return u"The disk's free space couldn't be read, so the snapshot wasn't kept.";
  }
  return u"";
}

// The capture time a snapshot's head records, as the writer writes it ("2026-11-25T21:12:03Z"), in ms since 1970; nothing for any other text.
inline std::optional<int64_t> SnapshotCapturedMs(std::string_view iso) {
  if (iso.size() != 20 || iso[4] != '-' || iso[7] != '-' || iso[10] != 'T' || iso[13] != ':' || iso[16] != ':' || iso[19] != 'Z')
    return std::nullopt;
  auto number = [&](size_t at, size_t length, int* out) {
    int value = 0;
    for (size_t i = at; i < at + length; ++i) {
      if (iso[i] < '0' || iso[i] > '9') return false;
      value = value * 10 + (iso[i] - '0');
    }
    *out = value;
    return true;
  };
  base::Time::Exploded exploded = {};
  if (!number(0, 4, &exploded.year) || !number(5, 2, &exploded.month) || !number(8, 2, &exploded.day_of_month) ||
      !number(11, 2, &exploded.hour) || !number(14, 2, &exploded.minute) || !number(17, 2, &exploded.second))
    return std::nullopt;
  base::Time time;
  if (!base::Time::FromUTCExploded(exploded, &time)) return std::nullopt;
  return time.InMillisecondsSinceUnixEpoch();
}

// "4.2 MB", "820 KB", "1.3 GB" (powers of 1000, as macOS shows sizes).
inline std::string SnapshotBytesText(int64_t bytes) {
  if (bytes < 1000) return base::NumberToString(bytes < 0 ? 0 : bytes) + " bytes";
  if (bytes < 1000 * 1000) return base::NumberToString((bytes + 500) / 1000) + " KB";
  if (bytes < int64_t{1000} * 1000 * 1000) return base::StringPrintf("%.1f MB", bytes / 1e6);
  return base::StringPrintf("%.1f GB", bytes / 1e9);
}

// ---- The index of a Profile's snapshots ----

struct SnapshotEntry {
  std::string id;
  std::string url;      // the live page
  std::string title;
  std::string site;
  std::string mode;     // "page" or "reader"
  int64_t captured_ms = 0;
  int64_t bytes = 0;
  bool operator==(const SnapshotEntry&) const = default;
};

inline std::string SnapshotIndexText(const std::vector<SnapshotEntry>& entries) {
  base::ListValue list;
  for (const auto& e : entries) {
    base::DictValue d;
    d.Set("id", e.id);
    d.Set("url", e.url);
    d.Set("title", e.title);
    d.Set("site", e.site);
    d.Set("mode", e.mode);
    d.Set("capturedAt", base::NumberToString(e.captured_ms));
    d.Set("bytes", base::NumberToString(e.bytes));
    list.Append(std::move(d));
  }
  base::DictValue root;
  root.Set("v", 1);
  root.Set("snapshots", std::move(list));
  std::string text;
  base::JSONWriter::Write(root, &text);
  return text;
}

// Entries with a valid id, once each; anything else in the file is dropped.
inline std::vector<SnapshotEntry> ParseSnapshotIndex(std::string_view text) {
  std::vector<SnapshotEntry> out;
  std::optional<base::Value> root = base::JSONReader::Read(text, base::JSON_PARSE_CHROMIUM_EXTENSIONS);
  const base::DictValue* dict = root ? root->GetIfDict() : nullptr;
  const base::ListValue* list = dict ? dict->FindList("snapshots") : nullptr;
  if (!list) return out;
  for (const auto& value : *list) {
    const base::DictValue* d = value.GetIfDict();
    const std::string* id = d ? d->FindString("id") : nullptr;
    if (!id || !IsSnapshotId(*id)) continue;
    bool seen = false;
    for (const auto& e : out) seen = seen || e.id == *id;
    if (seen) continue;
    SnapshotEntry e;
    e.id = *id;
    auto text_of = [&](const char* key) {
      const std::string* s = d->FindString(key);
      return s ? *s : std::string();
    };
    e.url = text_of("url");
    if (const GURL url(e.url); url.has_username() || url.has_password()) e.url = SnapshotAddress(url).spec();
    e.title = text_of("title");
    e.site = text_of("site");
    e.mode = text_of("mode") == "reader" ? "reader" : "page";
    base::StringToInt64(text_of("capturedAt"), &e.captured_ms);
    base::StringToInt64(text_of("bytes"), &e.bytes);
    out.push_back(std::move(e));
  }
  return out;
}

inline int64_t SnapshotBytesUsed(const std::vector<SnapshotEntry>& entries) {
  int64_t total = 0;
  for (const auto& e : entries) total += e.bytes > 0 ? e.bytes : 0;
  return total;
}

}  // namespace crescent

#endif  // CRESCENT_SNAPSHOT_POLICY_H_
