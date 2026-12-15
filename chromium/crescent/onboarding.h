// Copyright 2026 Crescent Authors. MIT License.
// Crescent onboarding (chrome://crescent-welcome): first-run welcome, import,
// look, privacy/default-browser and shortcuts primer. Reopenable later.
#pragma once
#include <cstddef>
#include <optional>
#include "base/functional/callback.h"
#include <string>
#include <vector>
#include "base/files/file_path.h"
#include "base/memory/scoped_refptr.h"
class BrowserWindowInterface;
class Profile;
namespace content { class WebUIConfigMap; class WebContents; }
namespace crescent {
class SourceSafeStorage;
// The standalone setup window owns the continuation that opens the browser.
void AttachWelcomeCompletion(content::WebContents* contents, base::OnceClosure finish);
// Replays setup for this Profile in the desktop first-run window.
void ShowCrescentWelcome(BrowserWindowInterface* browser);
// Getting Started, served locally alongside welcome (onboarding/guide.*).
inline constexpr char kGuideURL[] = "chrome://crescent-welcome/guide";
// Opens Getting Started in `browser`, or activates it if already open there.
void ShowCrescentGuide(BrowserWindowInterface* browser);
// Prepare the local guide while setup may still have no browser window.
// Every computer gets a copy outside the synced library.
void SeedCrescentWelcomeLibrary(Profile* profile,
                               BrowserWindowInterface* browser = nullptr);
struct WelcomePin {
  std::string url;
  std::string title;
};
void StageWelcomeFavorites(Profile* profile,
                           const std::vector<WelcomePin>& favorites,
                           BrowserWindowInterface* browser = nullptr);
void OpenCrescentGuideAfterWelcome(Profile* profile);
// An import during first setup brought the source's Favorites: Welcome's own Favorites are left out. Kept in the Profile (Welcome's library prefs), so that a restart between the import and the end of
// setup still knows.
void NoteImportBroughtFavorites(Profile* profile);
bool ImportBroughtFavorites(Profile* profile);
// Consume the first-run state when the normal browser window is ready.
void MaterializeCrescentWelcomeLibrary(BrowserWindowInterface* browser);
// Opens the native import sheet with `source` (a name from import_sources.h)
// selected and, when `path` is given, that data folder previewed. The user
// reviews and confirms the import there. Empty `source` opens it blank.
// `key` is the source's Safe Storage key the welcome page's preview already
// asked macOS for, so the sheet doesn't ask again; may be null.
// Implemented in browser_import_view.cc (feature CrescentBrowserImportPreview).
// kRunTaken: the ImportAutoRun's run id was used before; nothing opened.
enum class ImportSheetResult { kOpened, kAlreadyOpen, kUnavailable, kRunTaken };
// What the welcome page already chose (owner, 2026-12-08: one confirmation, on the page): the source Profiles
// to import, by the source tokens its preview returned, and whether to bring saved passwords. With tokens the
// sheet starts the import as soon as its own preview is read, shows only the progress, and closes itself when
// the import is saved (it stays open to explain anything that went wrong). Without them the person chooses in
// the sheet. Either way `run`, the page's id for this sheet, records what became of it (ImportRunFor).
struct ImportAutoRun {
  std::string run;
  std::vector<std::string> tokens;
  bool passwords = false;
};
ImportSheetResult ShowBrowserImportFor(content::WebContents* contents, BrowserWindowInterface* browser,
                                       const std::string& source,
                                       const base::FilePath& path,
                                       scoped_refptr<SourceSafeStorage> key,
                                       std::optional<ImportAutoRun> auto_run = std::nullopt);
// Where the import sheet is with one source Profile (by its source token)
// while it reads, creates and saves it: `fraction` 0-1 of that Profile's
// steps (negative while the length is unknown) and the step's name. Empty when
// that Profile is not being imported now. Implemented in browser_import_view.cc.
struct ImportProgress {
  double fraction = -1;
  std::string step;
};
std::optional<ImportProgress> ImportProgressFor(const std::string& source_token);
// Whether an import sheet is open now (one at a time): the welcome page opens the next source's sheet only when
// the last one has closed, by itself or by the person after reading its summary.
bool ImportSheetOpen();
// The ids (import_sources.h) of the sources the import sheet opened from `profile` has created
// or added to Profiles from since the browser started, whichever folder or file it read.
// Implemented in browser_import_view.cc.
std::vector<std::string> SourcesImportedThisSession(const Profile* profile);
// What became of the sheet opened under a welcome page's run id: `saved` once an import it ran was saved (with
// the id of the browser it came from, import_sources.h, and its counts), `closed` once the sheet is gone, saved or
// not. Empty for an id no sheet was opened under, or one forgotten long after its sheet closed (the newest 64 are
// kept). This run's outcome, never the importer journal, tells the page a source is done: a Profile imported on
// an earlier day is in the journal before this run has done anything.
struct ImportRunOutcome {
  bool saved = false;
  bool closed = false;
  std::string source;
  size_t created = 0;
  size_t updated = 0;
};
std::optional<ImportRunOutcome> ImportRunFor(const std::string& run);
// Registers chrome://crescent-welcome and chrome://crescent-start (the Start
// Page, start_page_ui.cc) with the WebUI config map.
void RegisterCrescentWebUIConfigs(content::WebUIConfigMap& map);
}  // namespace crescent
