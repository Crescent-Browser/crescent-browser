// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/snapshot_pdf_service.h"

#include <utility>
#include <vector>

#include "base/containers/span.h"
#include "crescent/snapshot_pdf_reader.h"
#include "mojo/public/cpp/base/big_buffer.h"
#include "third_party/skia/include/core/SkImageInfo.h"

namespace crescent {

SnapshotPdfService::SnapshotPdfService(mojo::PendingReceiver<mojom::SnapshotPdfReader> receiver) : receiver_(this, std::move(receiver)) {}

SnapshotPdfService::~SnapshotPdfService() = default;

void SnapshotPdfService::Read(mojo_base::BigBuffer pdf, const std::string& url, const std::string& title, int64_t captured_ms, ReadCallback callback) {
  SnapshotPdfRead read = ReadSnapshotPdf(base::span<const uint8_t>(pdf), url, title, captured_ms);
  auto result = mojom::SnapshotPdfResult::New();
  result->json = mojo_base::BigBuffer(base::as_byte_span(read.json));
  for (SnapshotPdfImage& image : read.images) {
    const SkBitmap& bitmap = image.bitmap;
    if (bitmap.drawsNothing()) continue;
    // Straight RGBA, as the writer takes it.
    std::vector<uint8_t> rgba(static_cast<size_t>(bitmap.width()) * bitmap.height() * 4);
    const SkImageInfo info = SkImageInfo::Make(bitmap.width(), bitmap.height(), kRGBA_8888_SkColorType, kUnpremul_SkAlphaType);
    if (!bitmap.readPixels(info, rgba.data(), static_cast<size_t>(bitmap.width()) * 4, 0, 0)) continue;
    result->images.push_back(mojom::SnapshotPdfImage::New(std::move(image.id), static_cast<uint32_t>(bitmap.width()), static_cast<uint32_t>(bitmap.height()),
                                                          mojo_base::BigBuffer(rgba), image.graphic));
  }
  std::move(callback).Run(std::move(result));
}

}  // namespace crescent
