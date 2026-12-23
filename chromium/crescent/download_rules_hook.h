// Copyright 2026 Crescent Authors. MIT License.
// Where Chromium's choice of a download's target asks about the person's download rules (downloads.toml; patch 0021 in download_target_determiner.cc). Declarations only:
// the rules are crescent/download_rules.h, which is built with the browser view and sets the hook. With no hook set, nothing is different. UI thread.
#ifndef CRESCENT_DOWNLOAD_RULES_HOOK_H_
#define CRESCENT_DOWNLOAD_RULES_HOOK_H_

#include "base/files/file_path.h"
#include "base/functional/callback.h"

namespace download {
class DownloadItem;
}

namespace crescent {

class DownloadRulesHook {
 public:
  // What a rule gives: the folder and the name to use, and which of the two are the rule's.
  using Applied = base::OnceCallback<void(const base::FilePath& directory, const base::FilePath& file_name, bool folder_set, bool name_set)>;
  // What the second look at a rule's folder gives: empty when nothing changes; else where the download goes instead, the rule being left out.
  using Rechecked = base::OnceCallback<void(const base::FilePath& directory, const base::FilePath& file_name)>;

  // A download that has no forced path: `directory` and `file_name` are what Chromium chose. False when no rule matches: then nothing is done and `done` is not run.
  // Else `done` runs once, later.
  virtual bool Apply(download::DownloadItem* item, const base::FilePath& directory, const base::FilePath& file_name, bool folder_managed, Applied done) = 0;
  // Right before the path is reserved, for a download a rule gave a folder. False when there is nothing to look at; else `done` runs once, later.
  virtual bool Recheck(download::DownloadItem* item, Rechecked done) = 0;
  // An extension chose another name or folder: the download is no longer where a rule put it.
  virtual void Overridden(download::DownloadItem* item) = 0;

 protected:
  virtual ~DownloadRulesHook() = default;
};

// Null until the first window.
DownloadRulesHook* GetDownloadRulesHook();
void SetDownloadRulesHook(DownloadRulesHook* hook);

}  // namespace crescent

#endif  // CRESCENT_DOWNLOAD_RULES_HOOK_H_
