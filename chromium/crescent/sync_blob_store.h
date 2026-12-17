// Copyright 2026 Crescent Authors. MIT License.
// The Hub's files (SPEC 8.8: saved pages and icons, sealed by the devices) on Chromium's file utilities: one file per hash in a folder beside the Hub's stores, written under a temporary
// name and renamed, so that a crash never leaves half a file under its hash. Not thread-safe: called with the Hub, on whatever sequence holds it.
#ifndef CRESCENT_SYNC_BLOB_STORE_H_
#define CRESCENT_SYNC_BLOB_STORE_H_

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/files/file_path.h"
#include <native/core/sync/hub.h>

namespace crescent {

class SyncBlobStore : public sync::BlobStore {
 public:
  // The folder of a Hub's files under its directory.
  static constexpr char kFolder[] = "blobs";

  explicit SyncBlobStore(base::FilePath directory);
  ~SyncBlobStore() override;

  bool Has(const std::string& hash) override;
  bool Put(const std::string& hash, const sync::Bytes& sealed) override;
  std::optional<sync::Bytes> Get(const std::string& hash) override;
  bool Delete(const std::string& hash) override;
  std::vector<std::pair<std::string, int64_t>> List() override;

 private:
  base::FilePath PathOf(const std::string& hash) const;  // empty for anything that is not a file's hash
  const base::FilePath directory_;
};

}  // namespace crescent

#endif  // CRESCENT_SYNC_BLOB_STORE_H_
