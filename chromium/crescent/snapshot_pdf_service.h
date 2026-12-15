// Copyright 2026 Crescent Authors. MIT License.
// The snapshot PDF reader's service, in its sandboxed process (registered in chrome/utility/services.cc).
#ifndef CRESCENT_SNAPSHOT_PDF_SERVICE_H_
#define CRESCENT_SNAPSHOT_PDF_SERVICE_H_

#include <string>

#include "crescent/snapshot_pdf.mojom.h"
#include "mojo/public/cpp/bindings/pending_receiver.h"
#include "mojo/public/cpp/bindings/receiver.h"

namespace crescent {

class SnapshotPdfService : public mojom::SnapshotPdfReader {
 public:
  explicit SnapshotPdfService(mojo::PendingReceiver<mojom::SnapshotPdfReader> receiver);
  SnapshotPdfService(const SnapshotPdfService&) = delete;
  SnapshotPdfService& operator=(const SnapshotPdfService&) = delete;
  ~SnapshotPdfService() override;

  // mojom::SnapshotPdfReader:
  void Read(mojo_base::BigBuffer pdf, const std::string& url, const std::string& title, int64_t captured_ms, ReadCallback callback) override;

 private:
  mojo::Receiver<mojom::SnapshotPdfReader> receiver_;
};

}  // namespace crescent

#endif  // CRESCENT_SNAPSHOT_PDF_SERVICE_H_
