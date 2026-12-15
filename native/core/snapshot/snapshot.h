// Copyright 2026 Crescent Authors. MIT License.
// Snapshots (docs/page-snapshots.md): the writer of Crescent Snapshot HTML 1.0.
//
// A snapshot is rebuilt, never copied. The extractor (extract.js, run by each app) reads the page into typed blocks; this writer builds the file from those
// blocks with its own fixed list of elements and attributes, its own stylesheet and its own Content-Security-Policy. Text is escaped and addresses are
// checked, so nothing of the page's markup, CSS or script can get into the file. The input format is in README.md next to this file.
//
// Images arrive decoded (RGBA) and are encoded here through an Encoder: webp.h (libwebp, the phone and the CMake build) or the host's own (Skia's
// libwebp on the desktop). The writer decides lossy or lossless and keeps the file under its size cap.
//
// C++20, the standard library and the sync core's JSON value (native/core/sync/json.h). No Chromium, no platform code.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace crescent::snapshot {

inline constexpr int kFormatMajor = 1;
inline constexpr int kFormatMinor = 0;
inline constexpr int kInputVersion = 1;  // the extractor's JSON ("v")

// What an image shows, which decides how it is encoded: a photo (or a video frame) lossy; a graphic (text, UI, charts, flat colour) lossless first.
enum class ImageKind { kPhoto, kGraphic };

// One picture the page showed, decoded by the app: straight (not premultiplied) RGBA, 8 bits per channel, rows of exactly width * 4 bytes.
struct Image {
  std::string id;  // the extractor's id: "i<n>" for page images, "s<n>" for screenshots
  ImageKind kind = ImageKind::kPhoto;
  int width = 0;
  int height = 0;
  std::vector<uint8_t> rgba;
  bool left_out = false;  // the caller had no room for this picture (its pixels aren't read): the copy says pictures were left out
};

struct Encoded {
  std::string bytes;
  std::string mime;  // image/webp, image/jpeg or image/png
  int width = 0;
  int height = 0;
};

class Encoder {
 public:
  virtual ~Encoder() = default;
  // Encodes `image` scaled to `width` pixels wide (1 <= width <= image.width; the height keeps the aspect ratio, at least 1). `quality` is 0..100 for a
  // lossy encoding; a lossless one ignores it. Returns false when it can't.
  virtual bool Encode(const Image& image, int width, int quality, bool lossless, Encoded* out) = 0;
};

// The writer's limits. The defaults are the plan's (docs/page-snapshots.md section 2), set generously so real snapshots can be observed first.
struct Limits {
  size_t max_bytes = 10u * 1024 * 1024;   // the whole file
  size_t max_text = 250000;               // characters (code points) of text, header excluded
  int max_images = 60;                    // page images
  size_t max_image_bytes = 500u * 1024;   // one page image, encoded
  int max_shots = 8;                      // screenshots of the parts that aren't text
  size_t max_shot_bytes = 1024u * 1024;   // one screenshot, encoded
  int max_shot_height = 2400;             // after scaling to the width below
  int64_t max_shot_pixels = 16000000;     // all screenshots together
  int width = 1000;                       // images and screenshots start at most this wide
  int min_width = 800;                    // and are narrowed down to this to fit
  int quality = 80;                       // lossy quality to start with
  int min_quality = 55;                   // and lowered down to this to fit
  int max_table_rows = 200;
  int max_table_columns = 20;
  int max_depth = 100;                    // deeper content is kept as its text
};

struct Result {
  bool ok = false;
  std::string error;  // when !ok: BAD_INPUT, BAD_VERSION, NO_CONTENT or TOO_LARGE
  std::string html;   // the file, UTF-8
  // What the copy lost, as codes: the extractor's own ("preview", "pages:<shown>:<of>", "images-only"), plus "shortened" (text cut) and
  // "images-left-out", which the file also says in its header, and "images-reduced" (lower quality or width to fit), which it doesn't: nothing
  // is missing from the page then.
  std::vector<std::string> notes;
  int images = 0;           // page images kept
  int shots = 0;            // screenshots kept
  int left_out = 0;         // images and screenshots referenced but not kept
  size_t text = 0;          // characters of text kept (a cut's ellipsis, a break and a rule count one each)
};

// Builds a snapshot from the extractor's JSON (README.md) and the decoded images it refers to. Images no block refers to are ignored; a block that
// refers to a missing or malformed image shows what it would have been instead.
Result Write(std::string_view extract_json, const std::vector<Image>& images, Encoder& encoder, const Limits& limits = Limits());

// What a reader learns from a file's head before showing it: the meta tags this writer puts first. A file without them is not a snapshot.
struct Info {
  bool ok = false;      // the file is a Crescent snapshot (it has a well-formed version)
  int major = 0;
  int minor = 0;
  bool can_show = false;  // this reader knows the major version (a newer minor version only adds what an older reader may ignore)
  std::string source;     // the page's address
  std::string captured;   // ISO 8601, UTC
  std::string site;
  std::string title;
  std::string mode;       // "page" or "reader"
};
Info Inspect(std::string_view html);

// Standard base64 with padding (RFC 4648 section 4).
std::string Base64(std::string_view bytes);

}  // namespace crescent::snapshot
