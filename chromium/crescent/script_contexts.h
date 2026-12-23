// Copyright 2026 Crescent Authors. MIT License.
// The browser contexts of the throwaway sessions of the control channel (docs/plans/v0.2/cli-and-agents.md, section 4.3): one for each session started with
// `--isolated`, off the record, of a kind of its own (never the one a private window has), made for that session and destroyed with it. It is marked
// (script_marks.h) before it has a window, with the session's place, and the mark is how the rest of the browser knows one. Only its downloads are on disk, in a
// folder of the session's that goes with it (native/core/control/server_files.h); nothing can be downloaded until that folder is there.
// Compiled into chrome/browser/ui/views/frame (patch 0024), macOS and Linux. UI thread.
#ifndef CRESCENT_SCRIPT_CONTEXTS_H_
#define CRESCENT_SCRIPT_CONTEXTS_H_

#include <string>
#include <vector>

#include "base/memory/raw_ptr.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/scoped_multi_source_observation.h"
#include "base/scoped_observation.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_observer.h"
#include "chrome/browser/ui/browser_window/public/browser_collection_observer.h"

class BrowserWindowInterface;
class GlobalBrowserCollection;

namespace base {
class SequencedTaskRunner;
}

namespace crescent {

class ScriptContexts : public ProfileObserver, public BrowserCollectionObserver {
 public:
  // `control_folder` is the data folder's "Crescent Control".
  explicit ScriptContexts(std::string control_folder);
  ScriptContexts(const ScriptContexts&) = delete;
  ScriptContexts& operator=(const ScriptContexts&) = delete;
  ~ScriptContexts() override;

  // Makes the context of the session in `place`, of a Profile of the person's. Null when windows of it may not be opened, as where private windows are turned
  // off, or when the place has one.
  Profile* Make(Profile* owner, const std::string& place);
  // Ends every context but those in these places.
  void Keep(const std::vector<std::string>& places);
  // Ends one. Nothing finds it by its place from now on. Its windows close, with no page of them asked, and it is destroyed, all in tasks of their own: this may
  // be called from inside one of those windows.
  void End(const std::string& place);

  // ProfileObserver:
  void OnProfileWillBeDestroyed(Profile* profile) override;
  // BrowserCollectionObserver:
  void OnBrowserClosed(BrowserWindowInterface* browser) override;

 private:
  struct Context {
    raw_ptr<Profile> profile;
    std::string folder;  // the id of its folder (control::MakeSessionDownloads)
  };
  void FolderMade(base::WeakPtr<Profile> profile, std::string downloads);
  void End(Profile* profile);
  void RemoveFolder(const std::string& folder);

  const std::string control_folder_;
  const scoped_refptr<base::SequencedTaskRunner> files_;  // folders are made and removed on it, in order, and the last also when the browser quits
  std::vector<Context> contexts_;
  base::ScopedMultiSourceObservation<Profile, ProfileObserver> profiles_{this};
  base::ScopedObservation<GlobalBrowserCollection, BrowserCollectionObserver> browsers_{this};
  base::WeakPtrFactory<ScriptContexts> weak_{this};
};

}  // namespace crescent

#endif  // CRESCENT_SCRIPT_CONTEXTS_H_
