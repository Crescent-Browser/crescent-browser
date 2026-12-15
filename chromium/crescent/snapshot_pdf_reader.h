// Copyright 2026 Crescent Authors. MIT License.
// A PDF as a snapshot (docs/page-snapshots.md, section 3.4): its text, read with PDFium, as the writer's blocks (native/core/snapshot/README.md), with a
// cover image of page 1, a picture of each page whose figures or tables the text loses, and only page pictures for a short scanned PDF. It parses
// untrusted bytes, so it runs in the sandboxed reader process (crescent/snapshot_pdf_service.h) and in its smoke, never in the browser process.
#ifndef CRESCENT_SNAPSHOT_PDF_READER_H_
#define CRESCENT_SNAPSHOT_PDF_READER_H_

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "base/containers/span.h"
#include "base/time/time.h"
#include "third_party/skia/include/core/SkBitmap.h"

namespace crescent {

// The plan's limits (docs/page-snapshots.md, section 2).
inline constexpr size_t kSnapshotPdfMaxBytes = 200u * 1024 * 1024;
inline constexpr int kSnapshotPdfMaxPages = 1000;
inline constexpr int kSnapshotPdfShownPages = 50;       // the text of the first 50 pages
inline constexpr int kSnapshotPdfScannedPages = 10;     // a PDF without text: up to 10 page pictures
inline constexpr int kSnapshotPdfPagePictures = 8;      // pictures of pages with figures or tables: counted with the screenshots
inline constexpr int kSnapshotPdfCoverWidth = 600;
inline constexpr int kSnapshotPdfPageWidth = 1000;
// How long a file may take to read: refused ("pdf-slow") within the browser's 60 s for the whole snapshot, so a hostile file can't keep this
// process busy after the browser has given up on it.
inline constexpr base::TimeDelta kSnapshotPdfReadTime = base::Seconds(40);

struct SnapshotPdfImage {
  std::string id;
  SkBitmap bitmap;  // N32, opaque
  bool graphic = true;
};

struct SnapshotPdfRead {
  // The writer's input, or {"v":1,"refused":{"code","message"}} with the codes pdf-large, pdf-locked, pdf-scanned, pdf-slow, empty and error.
  std::string json;
  std::vector<SnapshotPdfImage> images;
};

// `url` is the PDF's address (http or https), `title` the tab's title (used when the file has none), `captured_ms` the time it is taken.
SnapshotPdfRead ReadSnapshotPdf(base::span<const uint8_t> pdf, const std::string& url, const std::string& title, int64_t captured_ms);

}  // namespace crescent

#endif  // CRESCENT_SNAPSHOT_PDF_READER_H_
