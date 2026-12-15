// Copyright 2026 Crescent Authors. MIT License.
// The WebP encoder over libwebp and the C interface (CMake only: the desktop's GN build encodes with Skia). Decodes what it wrote with libwebp.
#include <webp/decode.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "native/core/snapshot/crescent_snapshot.h"
#include "native/core/snapshot/snapshot.h"
#include "native/core/snapshot/webp.h"

extern "C" int crescent_snapshot_header_is_c(void);

namespace {

using crescent::snapshot::Encoded;
using crescent::snapshot::Image;
using crescent::snapshot::ImageKind;

int g_checks = 0;
int g_failures = 0;
void Check(bool ok, const char* what, int line) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAILED line %d: %s\n", line, what);
  }
}
#define CHECK(x) Check((x), #x, __LINE__)

Image Photo(const std::string& id, int w, int h) {  // a smooth gradient with some texture
  Image image{id, ImageKind::kPhoto, w, h, std::vector<uint8_t>(static_cast<size_t>(w) * h * 4)};
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      uint8_t* p = &image.rgba[(static_cast<size_t>(y) * w + x) * 4];
      p[0] = static_cast<uint8_t>(x * 255 / w);
      p[1] = static_cast<uint8_t>(y * 255 / h);
      p[2] = static_cast<uint8_t>((x * y + (x ^ y)) & 0xFF);
      p[3] = 255;
    }
  }
  return image;
}

Image Screen(const std::string& id, int w, int h) {  // flat colours and thin "text" strokes, as a UI screenshot
  Image image{id, ImageKind::kGraphic, w, h, std::vector<uint8_t>(static_cast<size_t>(w) * h * 4, 255)};
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      uint8_t* p = &image.rgba[(static_cast<size_t>(y) * w + x) * 4];
      if (y < 40) { p[0] = 0x2b; p[1] = 0x26; p[2] = 0x45; }
      else if ((y / 18) % 2 == 0 && (x / 7) % 3 != 0 && ((x * 31 + y * 17) % 11) < 6 && x > 20 && x < w - 20) { p[0] = p[1] = p[2] = 0x1d; }
    }
  }
  return image;
}

bool IsWebp(const Encoded& e, bool lossless) {
  if (e.bytes.size() < 16 || e.mime != "image/webp") return false;
  if (std::memcmp(e.bytes.data(), "RIFF", 4) != 0 || std::memcmp(e.bytes.data() + 8, "WEBP", 4) != 0) return false;
  const std::string chunk = e.bytes.substr(12, 4);
  return lossless ? chunk == "VP8L" : (chunk == "VP8 " || chunk == "VP8X");
}

double Ms(std::chrono::steady_clock::time_point since) {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - since).count();
}

void Encodes() {
  crescent::snapshot::WebpEncoder encoder;
  Encoded e;
  const Image photo = Photo("i1", 2000, 1200);
  auto t = std::chrono::steady_clock::now();
  CHECK(encoder.Encode(photo, 1000, 80, false, &e));
  const double lossy_ms = Ms(t);
  CHECK(IsWebp(e, false));
  int w = 0, h = 0;
  CHECK(WebPGetInfo(reinterpret_cast<const uint8_t*>(e.bytes.data()), e.bytes.size(), &w, &h) && w == 1000 && h == 600);
  CHECK(e.width == 1000 && e.height == 600);
  const size_t at80 = e.bytes.size();
  CHECK(encoder.Encode(photo, 1000, 55, false, &e) && e.bytes.size() < at80);

  const Image screen = Screen("s1", 1000, 2400);
  t = std::chrono::steady_clock::now();
  CHECK(encoder.Encode(screen, 1000, 100, true, &e));
  const double lossless_ms = Ms(t);
  CHECK(IsWebp(e, true));
  // lossless is exact
  int dw = 0, dh = 0;
  uint8_t* decoded = WebPDecodeRGBA(reinterpret_cast<const uint8_t*>(e.bytes.data()), e.bytes.size(), &dw, &dh);
  CHECK(decoded && dw == 1000 && dh == 2400 && std::memcmp(decoded, screen.rgba.data(), screen.rgba.size()) == 0);
  WebPFree(decoded);
  std::printf("lossy 1000x600 %.0f ms (%zu bytes), lossless 1000x2400 %.0f ms (%zu bytes)\n", lossy_ms, at80, lossless_ms, e.bytes.size());

  // a picture taller than WebP allows is written narrower by the writer; the encoder itself refuses it
  const Image tall = Photo("t1", 800, 20000);
  CHECK(!encoder.Encode(tall, 800, 80, false, &e));
  const auto written = crescent::snapshot::Write(
      "{\"v\":1,\"url\":\"https://example.com/\",\"title\":\"t\",\"capturedAt\":1,\"blocks\":[{\"t\":\"img\",\"src\":\"t1\"}]}", {tall}, encoder);
  CHECK(written.ok && written.images == 1 && written.left_out == 0);
  // transparent pixels survive a lossless encode
  Image clear = Screen("c1", 64, 64);
  for (size_t i = 3; i < clear.rgba.size(); i += 8) clear.rgba[i] = 0;
  CHECK(encoder.Encode(clear, 64, 100, true, &e));
  int cw = 0, ch = 0;
  uint8_t* back = WebPDecodeRGBA(reinterpret_cast<const uint8_t*>(e.bytes.data()), e.bytes.size(), &cw, &ch);
  bool alpha_kept = back != nullptr;
  for (size_t i = 3; back && i < clear.rgba.size(); i += 4) alpha_kept = alpha_kept && back[i] == clear.rgba[i];
  CHECK(alpha_kept);
  WebPFree(back);

  // refusals
  CHECK(!encoder.Encode(photo, 2001, 80, false, &e));
  CHECK(!encoder.Encode(photo, 0, 80, false, &e));
  Image bad = photo;
  bad.rgba.resize(10);
  CHECK(!encoder.Encode(bad, 100, 80, false, &e));
}

void Writes() {
  crescent::snapshot::WebpEncoder encoder;
  const std::string json =
      "{\"v\":1,\"url\":\"https://example.com/a\",\"title\":\"A page\",\"capturedAt\":1764151200000,\"blocks\":[{\"t\":\"p\",\"c\":[\"Hello\"]},"
      "{\"t\":\"img\",\"src\":\"i1\",\"alt\":\"photo\"},{\"t\":\"shot\",\"src\":\"s1\",\"kind\":\"widget\"}]}";
  const auto r = crescent::snapshot::Write(json, {Photo("i1", 800, 500), Screen("s1", 600, 400)}, encoder);
  CHECK(r.ok && r.images == 1 && r.shots == 1);
  CHECK(r.html.find("data:image/webp;base64,UklGR") != std::string::npos);  // "RIFF" in base64
}

void CInterface() {
  CHECK(crescent_snapshot_header_is_c() == 1 + CRESCENT_SNAPSHOT_ABI_VERSION + 1);
  CHECK(crescent_snapshot_abi_version() == CRESCENT_SNAPSHOT_ABI_VERSION);
  const Image photo = Photo("i1", 300, 200);
  const crescent_snapshot_image images[] = {{"i1", CRESCENT_SNAPSHOT_PHOTO, 300, 200, photo.rgba.data()}};
  const std::string json =
      "{\"v\":1,\"url\":\"https://example.com/a\",\"title\":\"A \\\"page\\\"\",\"site\":\"Ex\",\"capturedAt\":1764151200000,\"mode\":\"reader\","
      "\"blocks\":[{\"t\":\"p\",\"c\":[\"Hello\"]},{\"t\":\"img\",\"src\":\"i1\"},{\"t\":\"img\",\"src\":\"i2\",\"alt\":\"gone\"}]}";
  crescent_buffer html{}, info{};
  CHECK(crescent_snapshot_write(json.data(), json.size(), images, 1, nullptr, &html, &info) == CRESCENT_OK);
  const std::string info_text(reinterpret_cast<const char*>(info.data), info.size);
  CHECK(info_text.find("\"ok\":true") != std::string::npos);
  CHECK(info_text.find("\"images\":1") != std::string::npos && info_text.find("\"leftOut\":1") != std::string::npos);
  CHECK(info_text.find("\"bytes\":" + std::to_string(html.size)) != std::string::npos);
  CHECK(info.data[info.size] == 0 && html.data[html.size] == 0);
  crescent_buffer inspected{};
  CHECK(crescent_snapshot_inspect(html.data, html.size, &inspected) == CRESCENT_OK);
  const std::string inspected_text(reinterpret_cast<const char*>(inspected.data), inspected.size);
  CHECK(inspected_text ==
        "{\"canShow\":true,\"captured\":\"2025-11-26T10:00:00Z\",\"major\":1,\"minor\":0,\"mode\":\"reader\",\"ok\":true,\"site\":\"Ex\","
        "\"source\":\"https://example.com/a\",\"title\":\"A \\\"page\\\"\"}");
  crescent_buffer_free(&inspected);
  crescent_buffer_free(&html);
  crescent_buffer_free(&info);

  // A refused page: OK status, empty file, the code in info.
  const std::string empty = "{\"v\":1,\"url\":\"https://example.com/a\",\"title\":\"\",\"capturedAt\":1,\"blocks\":[]}";
  CHECK(crescent_snapshot_write(empty.data(), empty.size(), nullptr, 0, nullptr, &html, &info) == CRESCENT_OK);
  CHECK(html.size == 0 && std::string(reinterpret_cast<const char*>(info.data), info.size) == "{\"error\":\"NO_CONTENT\",\"ok\":false}");
  crescent_buffer_free(&html);
  crescent_buffer_free(&info);

  // Limits.
  CHECK(crescent_snapshot_write(json.data(), json.size(), images, 1, "{\"maxImages\":0}", &html, &info) == CRESCENT_OK);
  CHECK(std::string(reinterpret_cast<const char*>(info.data), info.size).find("\"images\":0") != std::string::npos);
  crescent_buffer_free(&html);
  crescent_buffer_free(&info);
  CHECK(crescent_snapshot_write(json.data(), json.size(), images, 1, "{\"maxBytes\":1}", &html, &info) == CRESCENT_ERR_INVALID_ARGUMENT);
  CHECK(crescent_snapshot_write(json.data(), json.size(), images, 1, "nope", &html, &info) == CRESCENT_ERR_INVALID_ARGUMENT);

  // Misuse.
  CHECK(crescent_snapshot_write(nullptr, 0, nullptr, 0, nullptr, &html, &info) == CRESCENT_ERR_INVALID_ARGUMENT);
  CHECK(crescent_snapshot_write(json.data(), json.size(), nullptr, 1, nullptr, &html, &info) == CRESCENT_ERR_INVALID_ARGUMENT);
  const crescent_snapshot_image no_pixels[] = {{"i1", CRESCENT_SNAPSHOT_PHOTO, 300, 200, nullptr}};
  CHECK(crescent_snapshot_write(json.data(), json.size(), no_pixels, 1, nullptr, &html, &info) == CRESCENT_ERR_INVALID_ARGUMENT);
  CHECK(crescent_snapshot_write(json.data(), json.size(), images, 1, nullptr, nullptr, &info) == CRESCENT_ERR_INVALID_ARGUMENT);
  CHECK(crescent_snapshot_inspect(nullptr, 5, &inspected) == CRESCENT_ERR_INVALID_ARGUMENT);
  const char other[] = "<html><head></head></html>";
  CHECK(crescent_snapshot_inspect(reinterpret_cast<const uint8_t*>(other), sizeof other - 1, &inspected) == CRESCENT_OK);
  CHECK(std::string(reinterpret_cast<const char*>(inspected.data), inspected.size) == "{\"ok\":false}");
  crescent_buffer_free(&inspected);
}

}  // namespace

int main() {
  Encodes();
  Writes();
  CInterface();
  if (g_failures) {
    std::fprintf(stderr, "SNAPSHOT_WEBP_FAIL: %d of %d checks failed\n", g_failures, g_checks);
    return 1;
  }
  std::printf("SNAPSHOT_WEBP_PASS\n%d checks, 0 failures\n", g_checks);
  return 0;
}
