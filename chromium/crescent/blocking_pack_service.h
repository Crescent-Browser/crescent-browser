// Copyright 2026 Crescent Authors. MIT License.
// Keeps the blocking pack on this computer up to date (docs/plans/blocking-pack.md): one per browser, on the UI thread. A little after the browser starts and every 4 to 6 hours it reads
// the pack's small signed description, and downloads the pack only when that names a newer one. It writes the pack and its state file; every Profile then installs it from
// disk (blocking_pack_loader.h). Without a pinned key, or with ad blocking switched off, it asks for nothing.
//
// A fetch that fails, a description that is not accepted or a file that is not the one described changes nothing: the pack in use stays, and without one the blocker in the app does
// the work. The pack is taken away only by a description, signed like any other, that revokes the version in use.
#pragma once

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/weak_ptr.h"
#include "base/timer/wall_clock_timer.h"
#include "native/core/blocking_pack/manifest.h"
#include "url/gurl.h"

namespace network {
class SimpleURLLoader;
}

namespace crescent {

class BlockingPackService {
 public:
  // Starts the one service of the browser, once the browser process is up; Stop() ends it before that goes down. `app_version`: Crescent's own.
  static void Start(const std::string& app_version);
  static void Stop();

  ~BlockingPackService();
  BlockingPackService(const BlockingPackService&) = delete;
  BlockingPackService& operator=(const BlockingPackService&) = delete;

 private:
  explicit BlockingPackService(const std::string& app_version);

  void ScheduleNext(base::TimeDelta delay);
  void Check();
  void OnManifest(std::optional<std::string> body);
  void OnInstalledVersion(blocking_pack::Manifest manifest, std::string installed);
  void Download(blocking_pack::Manifest manifest);
  void OnDownloaded(blocking_pack::Manifest manifest, base::FilePath file);
  void OnChanged(int64_t sequence, bool changed);
  void Accepted(int64_t sequence);
  void Finish(const char* outcome);

  std::unique_ptr<network::SimpleURLLoader> NewLoader(const GURL& url) const;
  bool MayUse(const GURL& url) const;

  const std::string app_version_;
  GURL manifest_url_;
  bool test_server_ = false;
  std::vector<update::PinnedKey> keys_;
  base::WallClockTimer timer_;
  std::unique_ptr<network::SimpleURLLoader> loader_;
  base::WeakPtrFactory<BlockingPackService> weak_factory_{this};
};

}  // namespace crescent
