// Copyright 2026 Crescent Authors. MIT License.
// downloads.toml in the browser, with local/downloads.toml laid over it (docs/plans/v0.2/files-and-rules.md, (g)): the folder and name a rule gives, chosen where Chromium determines a download's target
// (crescent/download_rules_hook.h), the record clean-up keeps of a file a rule placed, and opening a finished file (macOS). Private and guest windows get nothing of
// this. Chromium's checks, warnings, quarantine mark, "ask where to save" and a policy's folder are unchanged. UI thread. Compiled into
// //chrome/browser/ui/views/frame:browser_view.
//
// Opening is asked once, when the download completes (DownloadRulesFinished), for a rule kept in memory with the download: nothing is opened after a restart, for a
// download that was resumed after one, or a second time. What has to hold is in the core (config::DecideDownloadOpen). Two answers are made here with care:
//  - "Safe Browsing found nothing" is not taken for "it was looked up". Every address of the download is searched for in the local malware list
//    (SafeBrowsingDatabaseManager::CrescentProveDownloadUrlsUnlisted, patch 0026), and only a list that is here and up to date counts, still so right before the file is
//    opened. The list may be a general one and not one for downloads, and it says nothing about the file.
//  - The file that is opened is the one that was downloaded: it is read whole against the download's own hash through a handle, and the app is chosen, by the file's
//    type, before macOS is given a reference to that very file (crescent/download_open_mac.h). Never a path, and never "open this" with no app.
// The reading takes time, so what the person or a new list may have changed meanwhile is asked again after it (config::LateDownloadOpenRefusal). At most three files a
// minute, those being read included; one more is refused before anything is looked up or read. A file on a network volume is refused before that.
//
// While a rule has `open_with`, the browser remembers when a debugger or a script session last let go of a page of a normal window (config::DownloadProgramWatch).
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
// For Settings > Advanced: why the last file a rule was to open was not opened ("downloads.toml: rule bank did not open the last file: ..."). Empty when it was
// opened, and before the first one since the browser started.
std::string DownloadOpenStatusLine();

}  // namespace crescent

#endif  // CRESCENT_DOWNLOAD_RULES_H_
