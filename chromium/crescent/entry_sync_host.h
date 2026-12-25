// Copyright 2026 Crescent Authors. MIT License.
// "Sync my customizations" in the browser (docs/plans/v0.2/entry-sync.md, row 5): carries out what native/core/sync/entry_host.h asks for, one task at a time, and hands each answer
// back. It decides nothing itself. The vault is asked through `call`, the config folder through ConfigService (whose file sequence reads and writes it, and whose history has what was
// written), and what is kept between runs is in Local State (kEntrySyncPref). It knows nothing of how this computer reaches the vault: theme_sync_browser.cc says that for the browser,
// and entry_sync_smoke.cc for a test. Lives on the UI sequence. POSIX only: this file is not in the Windows build.
#ifndef CRESCENT_ENTRY_SYNC_HOST_H_
#define CRESCENT_ENTRY_SYNC_HOST_H_

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "base/callback_list.h"
#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "crescent/config_entries.h"
#include <native/core/sync/entry_host.h>
#include <native/core/sync/entry_hosts.h>
#include <native/core/sync/providers/openssl_crypto.h>

class PrefService;

namespace crescent {

class ConfigService;

class EntrySyncHost {
 public:
  // A task that has had no answer for this long is given up, with its pass. What still waits of it is not written or sent any more, and a late answer is not heard.
  static constexpr base::TimeDelta kTaskTimeout = base::Minutes(2);

  struct Options {
    Options();
    Options(Options&&);
    Options& operator=(Options&&);
    ~Options();

    base::RepeatingCallback<sync::EntryPlace()> place;  // asked before each step
    // As ThemeSyncHost's: the vault's answer to "status", "flush", "entryRecords" and "entryCommand", never inside the call. `still_wanted` is asked on
    // the vault's own sequences: before the question, right before a command is made, and right before it is sent. False: nothing is asked or made any more, and the answer is NOT_WANTED.
    base::RepeatingCallback<void(std::function<bool()> still_wanted, const std::string& action, const std::string& args, base::OnceCallback<void(std::string)> done)> call;
    base::RepeatingCallback<ConfigService*()> config;
    raw_ptr<PrefService> local_state = nullptr;
    base::FilePath notes_file;  // in a folder of the browser's own
  };

  explicit EntrySyncHost(Options options);
  EntrySyncHost(const EntrySyncHost&) = delete;
  EntrySyncHost& operator=(const EntrySyncHost&) = delete;
  ~EntrySyncHost();

  // Something may have changed: the switch, the config folder, the link, the party. Looks now, or as soon as the pass under way is over. When this computer stands elsewhere than when that pass
  // was begun, the pass is given up (sync::EntryHosts::cancelled), with every task of it that still waits.
  void Look();
  // For a notice that comes often, as each round of a joined computer does: gives the pass under way up when this computer stands elsewhere by now, before anything that is queued after the
  // notice, and else does nothing. (Every step asks for the place again anyway. This is for what is queued already.)
  void PlaceMayHaveChanged();
  const sync::EntryView& view() const { return host_.view(); }
  bool busy() const { return host_.busy(); }
  base::CallbackListSubscription Subscribe(base::RepeatingClosure callback);
  // A button of a question: the answer for the entries as they are shown now, and for no other version of them. The first press for a question counts, in whichever window it is.
  base::RepeatingClosure AnswerTo(std::vector<sync::EntryShown> asked, bool use_here);

 private:
  // Takes the next task: what is to be kept is kept first, then the task is carried out.
  void Go(sync::EntryTask task);
  void CarryOut(int run, sync::EntryTask task);
  void OnAnswer(int run, std::string answer);
  void OnRead(int run, ConfigEntriesRead read);
  void OnWritten(int run, ConfigEntriesWritten written);
  void OnNoted(int run, ConfigEntryNotes noted);
  void OnPressed(const std::vector<sync::EntryShown>& asked, bool use_here);
  void GiveUp();
  void Cancel();
  // Writes what host_ keeps to Local State, when it changed. True: it has a file more that a write may have left in another config folder, and the notes are about to forget that file.
  bool Keep();
  void Tell();

  Options options_;
  const sync::providers::OpenSslCrypto provider_;
  sync::EntryKept kept_;  // as it is in Local State
  sync::EntryHosts host_;  // one pass of it is a look at each file that has entries
  sync::EntryView told_;
  base::RepeatingClosureList subscribers_;
  int run_ = 0;  // the answer to an earlier task is not heard
  ConfigEntriesRead read_;  // what the next write is planned from
  sync::EntryCommands commands_;  // what the file of the next command was read with
  scoped_refptr<ConfigEntriesCancel> cancel_;  // of the pass under way, or of the last one
  base::OneShotTimer next_look_, watch_;
  base::WeakPtrFactory<EntrySyncHost> weak_{this};
};

}  // namespace crescent

#endif  // CRESCENT_ENTRY_SYNC_HOST_H_
