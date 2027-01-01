// Copyright 2026 Crescent Authors. MIT License.
// Keeps the blocking pack on this computer up to date (docs/plans/blocking-pack.md): one per browser, on the UI thread. A little after the browser starts and every 4 to 6 hours it reads
// the pack's small signed description, and downloads the pack only when that names a newer one. It writes the pack and its state file; every Profile then installs it from
// disk (blocking_pack_loader.h). Without a pinned key, or with ad blocking switched off, it asks for nothing.
//
// The description names the one pack to use, newer or older than the one here, or none. A fetch that fails, a description that is not accepted or a file that is not the one described
// changes nothing: the pack in use stays, and without one the blocker in the app does the work.
#pragma once

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/weak_ptr.h"
#include "base/timer/wall_clock_timer.h"
#include "components/prefs/pref_change_registrar.h"
#include "native/core/blocking_pack/manifest.h"
#include "url/gurl.h"

namespace network {
class SimpleURLLoader;
}

namespace crescent {

enum class BlockingPackWritten { kYes, kNotTheOne, kNotNow };  // kNotNow: the disk would not (full, for example), and may later

class BlockingPackService {
 public:
  // Starts the one service of the browser, once the browser process is up; Stop() ends it before that goes down. `app_version`: Crescent's own; empty when it is not known.
  // A development build then goes by Chromium's four numbers, as one on a Mac does (newer than any release); an official one takes no pack, and still gives one back.
  static void Start(const std::string& app_version);
  static void Stop();

  ~BlockingPackService();
  BlockingPackService(const BlockingPackService&) = delete;
  BlockingPackService& operator=(const BlockingPackService&) = delete;

 private:
  explicit BlockingPackService(const std::string& app_version);

  void ScheduleNext(base::TimeDelta delay);
  // One check, in order. Everything up to a downloaded file is given up when ad blocking is switched off (fetching_); what is written to disk after that is finished.
  void Check();
  void Fetch(blocking_pack::Record record, bool file_here);
  void OnManifest(blocking_pack::Record record, bool file_here, std::optional<std::string> body);
  void Download(blocking_pack::Manifest manifest, blocking_pack::Record before);
  void OnDownloaded(blocking_pack::Manifest manifest, blocking_pack::Record before, base::FilePath file);
  void OnWritten(int64_t sequence, BlockingPackWritten written);
  void Finish(const char* outcome);
  void FinishUnreached(const char* outcome);  // the network or the disk was not there: again in minutes, a few times
  void SwitchChanged();

  std::unique_ptr<network::SimpleURLLoader> NewLoader(const GURL& url) const;
  bool MayUse(const GURL& url) const;

  const std::string app_version_;
  GURL manifest_url_;
  bool test_server_ = false;
  std::vector<update::PinnedKey> keys_;
  base::WallClockTimer timer_;
  std::unique_ptr<network::SimpleURLLoader> loader_;
  PrefChangeRegistrar switch_;
  size_t unreached_ = 0;   // checks in a row that ended so
  bool writing_ = false;  // the disk is being changed: another check waits for it
  base::WeakPtrFactory<BlockingPackService> fetching_{this};
  base::WeakPtrFactory<BlockingPackService> weak_factory_{this};
};

}  // namespace crescent
