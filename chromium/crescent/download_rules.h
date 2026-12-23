// Copyright 2026 Crescent Authors. MIT License.
// downloads.toml in the browser (docs/plans/v0.2/files-and-rules.md, (g)): the folder and name a rule gives, chosen where Chromium determines a download's target
// (crescent/download_rules_hook.h), and the record clean-up keeps of a file a rule placed. `open_with` is read and not acted on: opening is not built. Private and guest
// windows get nothing of this. Chromium's checks, warnings, quarantine
// mark, "ask where to save" and a policy's folder are unchanged. UI thread. Compiled into //chrome/browser/ui/views/frame:browser_view.
#ifndef CRESCENT_DOWNLOAD_RULES_H_
#define CRESCENT_DOWNLOAD_RULES_H_

#include <string>

class Profile;

namespace download {
class DownloadItem;
}

namespace crescent {

// For each normal window: the first call sets the hook, follows downloads.toml and starts the clean-up sweeps; each Profile's moved files are read for the Library.
void EnsureDownloadRules(Profile* profile);
// The rule whose clean-up moved the file of this download to the Trash, or empty.
std::string DownloadTrashedByRule(Profile* profile, const std::string& guid);
// A regular Profile's download has just completed (crescent/hooks_browser.cc).
void DownloadRulesFinished(Profile* profile, download::DownloadItem* item);

}  // namespace crescent

#endif  // CRESCENT_DOWNLOAD_RULES_H_
