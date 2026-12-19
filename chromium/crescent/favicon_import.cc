// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/favicon_import.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <map>
#include <optional>
#include <set>
#include <string_view>

#include "base/numerics/byte_conversions.h"
#include "base/compiler_specific.h"
#include "base/containers/span.h"
#include "skia/ext/image_operations.h"
#include "sql/initialization.h"
#include "third_party/sqlite/sqlite3.h"
#include "ui/gfx/codec/png_codec.h"
#include "url/gurl.h"

namespace crescent {
namespace {

constexpr size_t kMaxRows = 200000;
constexpr size_t kMaxImageBytes = 256 * 1024;
constexpr int kMaxSide = 128;
constexpr int kFaviconIconType = 1;  // favicon_base::IconType::kFavicon.

struct Candidate {
  std::string icon_url;
  std::vector<uint8_t> png;
  int width = 0;
};

// Closer to 32 px is better; at equal distance the larger one wins.
bool Better(int width, const Candidate& current) {
  if (current.png.empty()) return true;
  const int a = std::abs(width - 32), b = std::abs(current.width - 32);
  return a < b || (a == b && width > current.width);
}

std::string Column(sqlite3_stmt* statement, int index) {
  const auto* text = reinterpret_cast<const char*>(sqlite3_column_text(statement, index));
  return text ? std::string(text, static_cast<size_t>(sqlite3_column_bytes(statement, index))) : std::string();
}

}  // namespace

std::vector<ImportedFavicon> ReadFaviconDatabase(base::span<const uint8_t> database,
                                                 const std::vector<std::string>& page_urls) {
  std::vector<ImportedFavicon> out;
  if (database.empty() || database.size() > kMaxFaviconDatabaseBytes || page_urls.empty()) return out;
  // SQLite reads the image in place; it must outlive the connection.
  std::vector<uint8_t> image(database.begin(), database.end());
  // Chromium builds SQLite without auto-initialisation; an in-memory
  // connection needs no VFS wrapper.
  sql::EnsureSqliteInitialized(/*create_wrapper=*/false);
  sqlite3* db = nullptr;
  if (sqlite3_open_v2(":memory:", &db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_MEMORY, nullptr) != SQLITE_OK) {
    if (db) sqlite3_close(db);
    return out;
  }
  const bool loaded = sqlite3_deserialize(db, "main", image.data(), static_cast<sqlite3_int64>(image.size()),
                                          static_cast<sqlite3_int64>(image.size()),
                                          SQLITE_DESERIALIZE_READONLY) == SQLITE_OK;
  sqlite3_stmt* statement = nullptr;
  if (loaded) {
    sqlite3_prepare_v2(db,
                       "SELECT m.page_url, f.url, b.width, b.image_data FROM icon_mapping m "
                       "JOIN favicons f ON f.id = m.icon_id "
                       "JOIN favicon_bitmaps b ON b.icon_id = m.icon_id "
                       "WHERE f.icon_type = ?",
                       -1, &statement, nullptr);
  }
  std::set<std::string> wanted;
  std::set<std::string> hosts;
  for (const auto& url : page_urls) {
    if (wanted.size() >= kMaxImportedFavicons) break;
    const GURL parsed(url);
    if (!parsed.is_valid() || !parsed.SchemeIsHTTPOrHTTPS()) continue;
    wanted.insert(parsed.spec());
    hosts.insert(std::string(parsed.host()));
  }
  std::map<std::string, Candidate> by_page, by_host;
  if (statement) {
    sqlite3_bind_int(statement, 1, kFaviconIconType);
    for (size_t rows = 0; rows < kMaxRows && sqlite3_step(statement) == SQLITE_ROW; ++rows) {
      const int width = sqlite3_column_int(statement, 2);
      const int bytes = sqlite3_column_bytes(statement, 3);
      if (width <= 0 || width > kMaxSide || bytes <= 0 || static_cast<size_t>(bytes) > kMaxImageBytes) continue;
      const GURL page(Column(statement, 0));
      if (!page.is_valid()) continue;
      const std::string host(page.host());
      const bool exact = wanted.contains(page.spec());
      if (!exact && !hosts.contains(host)) continue;
      const auto* blob = static_cast<const uint8_t*>(sqlite3_column_blob(statement, 3));
      if (!blob) continue;
      auto consider = [&](Candidate& slot) {
        if (!Better(width, slot)) return;
        slot.icon_url = Column(statement, 1);
        // SAFETY: SQLite returns a blob of exactly sqlite3_column_bytes() bytes.
        const auto data = UNSAFE_BUFFERS(base::span(blob, static_cast<size_t>(bytes)));
        slot.png.assign(data.begin(), data.end());
        slot.width = width;
      };
      if (exact) consider(by_page[page.spec()]);
      consider(by_host[host]);
    }
    sqlite3_finalize(statement);
  }
  sqlite3_close(db);

  std::map<std::string, std::optional<SkBitmap>> decoded;  // By icon URL.
  for (const auto& url : wanted) {
    const GURL parsed(url);
    const Candidate* candidate = nullptr;
    if (auto it = by_page.find(url); it != by_page.end()) candidate = &it->second;
    else if (auto host = by_host.find(std::string(parsed.host())); host != by_host.end()) candidate = &host->second;
    if (!candidate || candidate->png.empty() || !GURL(candidate->icon_url).is_valid()) continue;
    auto& bitmap = decoded[candidate->icon_url];
    if (!bitmap) {
      SkBitmap result = gfx::PNGCodec::Decode(candidate->png);
      if (result.isNull() || result.width() > kMaxSide || result.height() > kMaxSide) result.reset();
      bitmap = result;
    }
    if (bitmap->isNull()) continue;
    out.push_back({url, candidate->icon_url, *bitmap});
  }
  return out;
}


namespace {
uint32_t BigEndian32(base::span<const uint8_t> bytes, size_t at) {
  return base::U32FromBigEndian(bytes.subspan(at).first<4u>());
}
// A PNG's signature, then a whole IHDR chunk.
bool StartsAsPng(base::span<const uint8_t> png) {
  static constexpr std::array<uint8_t, 8> kSignature = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
  if (png.size() < 33) return false;
  for (size_t i = 0; i < 8; ++i) {
    if (png[i] != kSignature[i]) return false;
  }
  return BigEndian32(png, 8) == 13 && png[12] == 'I' && png[13] == 'H' && png[14] == 'D' && png[15] == 'R';
}
}  // namespace

SkBitmap DecodePageIconImage(base::span<const uint8_t> png) {
  constexpr uint32_t kLargestSide = 256;
  if (png.size() > kMaxPageIconImageBytes || !StartsAsPng(png)) return SkBitmap();
  const uint32_t width = BigEndian32(png, 16), height = BigEndian32(png, 20);
  if (width == 0 || height == 0 || width > kLargestSide || height > kLargestSide) return SkBitmap();
  SkBitmap decoded = gfx::PNGCodec::Decode(png);
  if (decoded.isNull() || decoded.width() != static_cast<int>(width) || decoded.height() != static_cast<int>(height)) return SkBitmap();
  const int side = std::max(decoded.width(), decoded.height());
  if (side <= kPageIconSide) return decoded;
  return skia::ImageOperations::Resize(decoded, skia::ImageOperations::RESIZE_BEST, std::max(1, decoded.width() * kPageIconSide / side),
                                       std::max(1, decoded.height() * kPageIconSide / side));
}

bool SyncIconHeaderOk(base::span<const uint8_t> png) {
  if (png.size() > kMaxSyncIconPngBytes || !StartsAsPng(png)) return false;
  if (BigEndian32(png, 16) != static_cast<uint32_t>(kSyncIconSide) || BigEndian32(png, 20) != static_cast<uint32_t>(kSyncIconSide)) return false;
  const uint8_t depth = png[24], color = png[25];
  const bool pair_ok = (color == 0 && (depth == 1 || depth == 2 || depth == 4 || depth == 8 || depth == 16)) || ((color == 2 || color == 4 || color == 6) && (depth == 8 || depth == 16)) ||
                       (color == 3 && (depth == 1 || depth == 2 || depth == 4 || depth == 8));
  return pair_ok && png[26] == 0 && png[27] == 0 && png[28] <= 1;  // compression 0, filter 0, interlace none or Adam7
}

SkBitmap DecodeSyncIcon(base::span<const uint8_t> png) {
  if (!SyncIconHeaderOk(png)) return SkBitmap();
  SkBitmap decoded = gfx::PNGCodec::Decode(png);
  if (decoded.isNull() || decoded.width() != kSyncIconSide || decoded.height() != kSyncIconSide) return SkBitmap();
  return decoded;
}

std::vector<SyncIconBitmap> DecodeSyncIcons(const std::vector<SyncIconPng>& icons) {
  std::vector<SyncIconBitmap> out;
  size_t total = 0;
  for (const SyncIconPng& icon : icons) {
    if (out.size() >= kMaxSyncIconsPerCall) break;
    total += icon.png.size();
    if (total > kMaxSyncIconBytesPerCall) break;
    SkBitmap bitmap = DecodeSyncIcon(icon.png);
    if (!bitmap.isNull()) out.push_back({icon.img, std::move(bitmap)});
  }
  return out;
}

}  // namespace crescent
