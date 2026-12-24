// Copyright 2026 Crescent Authors. MIT License.
// Opening a finished download for a rule's `open_with` (crescent/download_rules.h). A path can name another file by the time an app reads it, so what is handed to
// macOS is a file reference URL: it names the file itself, by its number on the disk, follows it when it is renamed or moved, and never means another file that was put
// at the old path. The handle the content was checked through stays open until macOS has answered, so the number is not given to another file.
#ifndef CRESCENT_DOWNLOAD_OPEN_MAC_H_
#define CRESCENT_DOWNLOAD_OPEN_MAC_H_

#include <memory>

#include "base/files/file_path.h"
#include "base/files/platform_file.h"
#include "base/functional/callback_forward.h"

namespace crescent {

class HeldDownload {
 public:
  // The file `file` is open on, found at `path`. Null when what is there now is another file, or when macOS has no reference to give (some network disks): then the
  // file cannot be tied to what is opened, and is not to be opened. Blocks.
  static std::unique_ptr<HeldDownload> Hold(const base::FilePath& path, base::ScopedPlatformFile file);

  HeldDownload(const HeldDownload&) = delete;
  HeldDownload& operator=(const HeldDownload&) = delete;
  ~HeldDownload();

  // Where the file is now; empty when it is gone. Blocks.
  base::FilePath WhereNow() const;

  // Asks macOS to show the file with `app`, an app and never a program. `done` gets whether it did. UI thread. No test calls this.
  static void Open(std::unique_ptr<HeldDownload> held, const base::FilePath& app, base::OnceCallback<void(bool)> done);

 private:
  struct Reference;
  HeldDownload(std::unique_ptr<Reference> reference, base::ScopedPlatformFile file);

  std::unique_ptr<Reference> reference_;
  base::ScopedPlatformFile file_;
};

// The app macOS opens files of this name's type with, chosen by the type and not by looking at a file; empty when there is none. Opens nothing. Blocks.
base::FilePath DefaultAppForDownload(const base::FilePath& file_name);

// The program inside `app` that macOS runs when it opens the app, as the app's own Info.plist names it; empty when there is none. Runs nothing. Blocks.
base::FilePath ProgramOfApp(const base::FilePath& app);

}  // namespace crescent

#endif  // CRESCENT_DOWNLOAD_OPEN_MAC_H_
