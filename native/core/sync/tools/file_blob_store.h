// Copyright 2026 Crescent Authors. MIT License.
// The Hub's files (SPEC 8.8) in a directory, one file per hash, for the headless dev Hub and tests. POSIX and std::filesystem; not the browser's (which keeps
// them with Chromium's file utilities). A file is written under a temporary name and renamed, so a crash never leaves half a file under its hash.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "native/core/sync/hub.h"

namespace crescent::sync::tools {

class FileBlobStore : public BlobStore {
 public:
  // `quota`: the most bytes of files kept (< 0: no limit).
  explicit FileBlobStore(std::string directory, int64_t quota = -1) : dir_(std::move(directory)), quota_(quota) {}
  bool Has(const std::string& hash) override;
  bool Put(const std::string& hash, const Bytes& sealed) override;
  std::optional<Bytes> Get(const std::string& hash) override;
  bool Delete(const std::string& hash) override;
  std::vector<std::pair<std::string, int64_t>> List() override;

 private:
  std::string PathOf(const std::string& hash) const;
  std::string dir_;
  int64_t quota_;
};

}  // namespace crescent::sync::tools
