// Copyright 2026 Crescent Authors. MIT License.
#include <iostream>
#include <string>
#include <vector>

#include "base/check.h"
#include "base/check_op.h"
#include "base/compiler_specific.h"
#include "base/containers/span.h"
#include "crescent/favicon_import.h"
#include "sql/initialization.h"
#include "third_party/skia/include/core/SkBitmap.h"
#include "third_party/sqlite/sqlite3.h"
#include "ui/gfx/codec/png_codec.h"

namespace {

std::vector<uint8_t> Png(int side, SkColor color) {
  SkBitmap bitmap;
  bitmap.allocN32Pixels(side, side);
  bitmap.eraseColor(color);
  return gfx::PNGCodec::EncodeBGRASkBitmap(bitmap, false).value();
}

void Exec(sqlite3* db, const char* sql) {
  CHECK_EQ(sqlite3_exec(db, sql, nullptr, nullptr, nullptr), SQLITE_OK) << sql;
}

void AddIcon(sqlite3* db, int id, const char* icon_url, int width, const std::vector<uint8_t>& png) {
  sqlite3_stmt* s = nullptr;
  if (width == 16) {
    CHECK_EQ(sqlite3_prepare_v2(db, "INSERT INTO favicons(id,url,icon_type) VALUES(?,?,1)", -1, &s, nullptr), SQLITE_OK);
    sqlite3_bind_int(s, 1, id);
    sqlite3_bind_text(s, 2, icon_url, -1, SQLITE_TRANSIENT);
    CHECK_EQ(sqlite3_step(s), SQLITE_DONE);
    sqlite3_finalize(s);
  }
  CHECK_EQ(sqlite3_prepare_v2(db, "INSERT INTO favicon_bitmaps(icon_id,width,image_data) VALUES(?,?,?)", -1, &s,
                              nullptr), SQLITE_OK);
  sqlite3_bind_int(s, 1, id);
  sqlite3_bind_int(s, 2, width);
  sqlite3_bind_blob(s, 3, png.data(), static_cast<int>(png.size()), SQLITE_TRANSIENT);
  CHECK_EQ(sqlite3_step(s), SQLITE_DONE);
  sqlite3_finalize(s);
}

void Map(sqlite3* db, const char* page, int id) {
  sqlite3_stmt* s = nullptr;
  CHECK_EQ(sqlite3_prepare_v2(db, "INSERT INTO icon_mapping(page_url,icon_id) VALUES(?,?)", -1, &s, nullptr), SQLITE_OK);
  sqlite3_bind_text(s, 1, page, -1, SQLITE_TRANSIENT);
  sqlite3_bind_int(s, 2, id);
  CHECK_EQ(sqlite3_step(s), SQLITE_DONE);
  sqlite3_finalize(s);
}

}  // namespace

int main() {
  sql::EnsureSqliteInitialized(/*create_wrapper=*/false);
  sqlite3* db = nullptr;
  CHECK_EQ(sqlite3_open(":memory:", &db), SQLITE_OK);
  Exec(db, "CREATE TABLE favicons(id INTEGER PRIMARY KEY, url LONGVARCHAR NOT NULL, icon_type INTEGER DEFAULT 1)");
  Exec(db, "CREATE TABLE favicon_bitmaps(id INTEGER PRIMARY KEY, icon_id INTEGER NOT NULL, width INTEGER, "
           "image_data BLOB)");
  Exec(db, "CREATE TABLE icon_mapping(id INTEGER PRIMARY KEY, page_url LONGVARCHAR NOT NULL, icon_id INTEGER)");
  AddIcon(db, 1, "https://mail.example.com/mail.ico", 16, Png(16, SK_ColorRED));
  AddIcon(db, 1, "https://mail.example.com/mail.ico", 32, Png(32, SK_ColorRED));
  AddIcon(db, 2, "https://docs.example.com/doc.ico", 16, Png(16, SK_ColorBLUE));
  Map(db, "https://mail.example.com/inbox", 1);
  Map(db, "https://docs.example.com/d/1", 2);
  sqlite3_int64 size = 0;
  unsigned char* bytes = sqlite3_serialize(db, "main", &size, 0);
  CHECK(bytes);
  // SAFETY: sqlite3_serialize returns `size` bytes.
  const auto serialized = UNSAFE_BUFFERS(base::span(bytes, static_cast<size_t>(size)));
  std::vector<uint8_t> database(serialized.begin(), serialized.end());
  sqlite3_free(bytes);
  sqlite3_close(db);

  const auto icons = crescent::ReadFaviconDatabase(
      database, {"https://mail.example.com/inbox", "https://docs.example.com/d/other", "https://none.example.com/",
                 "file:///etc/hosts"});
  CHECK_EQ(icons.size(), 2u);
  for (const auto& icon : icons) {
    if (icon.page_url == "https://mail.example.com/inbox") {
      CHECK_EQ(icon.bitmap.width(), 32);  // The 32 px bitmap is preferred.
      CHECK_EQ(icon.icon_url, "https://mail.example.com/mail.ico");
    } else {
      // No mapping for this page: another page of the same host gives its icon.
      CHECK_EQ(icon.page_url, "https://docs.example.com/d/other");
      CHECK_EQ(icon.icon_url, "https://docs.example.com/doc.ico");
    }
  }
  std::cout << "FAVICON_IMPORT_EXACT_AND_HOST_PASS\n";

  // Garbage, a truncated database and an empty request return nothing.
  const std::vector<uint8_t> garbage(4096, 0x5a);
  CHECK(crescent::ReadFaviconDatabase(garbage, {"https://mail.example.com/inbox"}).empty());
  const std::vector<uint8_t> truncated(database.begin(), database.begin() + database.size() / 3);
  CHECK(crescent::ReadFaviconDatabase(truncated, {"https://mail.example.com/inbox"}).size() <= 1);
  CHECK(crescent::ReadFaviconDatabase(database, {}).empty());
  std::cout << "FAVICON_IMPORT_INVALID_INPUT_PASS\n";

  // One picture of its own (Arc's sidebar icons): kept as it is up to 64 pixels, made smaller above that, refused when it is not a PNG of at most 256 pixels a side.
  CHECK_EQ(crescent::DecodePageIconImage(Png(16, SK_ColorRED)).width(), 16);
  CHECK_EQ(crescent::DecodePageIconImage(Png(64, SK_ColorRED)).getColor(5, 5), SK_ColorRED);
  const SkBitmap smaller = crescent::DecodePageIconImage(Png(192, SK_ColorGREEN));
  CHECK_EQ(smaller.width(), crescent::kPageIconSide);
  CHECK_EQ(smaller.height(), crescent::kPageIconSide);
  CHECK_EQ(smaller.getColor(30, 30), SK_ColorGREEN);
  CHECK(crescent::DecodePageIconImage(Png(257, SK_ColorRED)).isNull());
  CHECK(crescent::DecodePageIconImage({}).isNull());
  CHECK(crescent::DecodePageIconImage(garbage).isNull());
  std::vector<uint8_t> half_picture = Png(64, SK_ColorRED);
  half_picture.resize(half_picture.size() / 2);
  CHECK(crescent::DecodePageIconImage(half_picture).isNull());
  std::vector<uint8_t> false_size = Png(64, SK_ColorRED);  // says 65535 pixels: refused before anything is decoded
  false_size[18] = 0xff, false_size[19] = 0xff;
  CHECK(crescent::DecodePageIconImage(false_size).isNull());
  std::cout << "FAVICON_IMPORT_PICTURES_PASS\n";

  // Synced site icons (SPEC 6.12) are decoded here, in the sandbox: exactly 32 x 32, limits checked before anything is decoded, and whatever else comes back as nothing.
  const std::vector<uint8_t> good = Png(32, SK_ColorGREEN);
  CHECK(good.size() <= crescent::kMaxSyncIconPngBytes) << good.size();
  CHECK(crescent::SyncIconHeaderOk(good));
  const SkBitmap decoded = crescent::DecodeSyncIcon(good);
  CHECK(!decoded.isNull());
  CHECK_EQ(decoded.width(), 32);
  CHECK_EQ(decoded.height(), 32);
  CHECK_EQ(decoded.getColor(5, 5), SK_ColorGREEN);
  CHECK(crescent::DecodeSyncIcon(Png(16, SK_ColorRED)).isNull());   // another size
  CHECK(crescent::DecodeSyncIcon(Png(64, SK_ColorRED)).isNull());
  CHECK(crescent::DecodeSyncIcon(std::vector<uint8_t>()).isNull());  // nothing
  CHECK(crescent::DecodeSyncIcon(std::vector<uint8_t>(40, 0x5a)).isNull());  // not a PNG
  std::vector<uint8_t> cut(good.begin(), good.begin() + good.size() / 2);  // truncated in the middle of its data
  CHECK(crescent::SyncIconHeaderOk(cut));
  CHECK(crescent::DecodeSyncIcon(cut).isNull());
  std::vector<uint8_t> wrong_signature = good;
  wrong_signature[1] = 'X';
  CHECK(!crescent::SyncIconHeaderOk(wrong_signature));
  std::vector<uint8_t> wrong_size = good;  // an IHDR that claims 33 x 32 (the stream inside is not looked at)
  wrong_size[19] = 33;
  CHECK(!crescent::SyncIconHeaderOk(wrong_size));
  std::vector<uint8_t> huge = good;  // an IHDR that claims 65535 x 65535: refused before the decoder allocates anything
  huge[18] = 0xff, huge[19] = 0xff, huge[22] = 0xff, huge[23] = 0xff;
  CHECK(!crescent::SyncIconHeaderOk(huge));
  CHECK(crescent::DecodeSyncIcon(huge).isNull());
  std::vector<uint8_t> bad_depth = good;  // colour type 2 (RGB) with a bit depth of 1 is not a PNG
  bad_depth[24] = 1, bad_depth[25] = 2;
  CHECK(!crescent::SyncIconHeaderOk(bad_depth));
  std::vector<uint8_t> too_big = good;  // more bytes than a record can hold: not looked at
  too_big.resize(crescent::kMaxSyncIconPngBytes + 1, 0);
  CHECK(!crescent::SyncIconHeaderOk(too_big));
  CHECK(crescent::DecodeSyncIcon(too_big).isNull());
  std::vector<uint8_t> padded = good;  // bytes after the end of the picture are not read, and it still fits
  padded.resize(crescent::kMaxSyncIconPngBytes, 0);
  CHECK(!crescent::DecodeSyncIcon(padded).isNull());
  std::vector<crescent::SyncIconPng> batch = {{"a", good}, {"b", Png(16, SK_ColorRED)}, {"c", cut}, {"d", good}};
  const auto out = crescent::DecodeSyncIcons(batch);
  CHECK_EQ(out.size(), 2u);
  CHECK_EQ(out[0].img, "a");
  CHECK_EQ(out[1].img, "d");
  std::vector<crescent::SyncIconPng> many(crescent::kMaxSyncIconsPerCall + 10, crescent::SyncIconPng{"x", good});
  CHECK_EQ(crescent::DecodeSyncIcons(many).size(), crescent::kMaxSyncIconsPerCall);  // at most 1024 are looked at
  std::cout << "FAVICON_IMPORT_SYNC_ICONS_PASS\n";
  return 0;
}
