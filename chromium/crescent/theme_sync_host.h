// Copyright 2026 Crescent Authors. MIT License.
// Opt-in theme sync in the browser (issue #281, item 4): looks at the themes folder and the vault, runs the plan (native/core/sync/theme_sync.h), writes the
// files (theme_sync_files.h), sends the commands and keeps the memory (theme_host.h). It knows nothing of how this computer reaches the vault: theme_sync_browser.cc
// says that for the browser, and theme_sync_smoke.cc for a test. Lives on the UI sequence; the files are read and written on `file_runner`.
#ifndef CRESCENT_THEME_SYNC_HOST_H_
#define CRESCENT_THEME_SYNC_HOST_H_

#include <atomic>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "base/callback_list.h"
#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/ref_counted.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/task/sequenced_task_runner.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include <native/core/sync/config_link.h>
#include <native/core/sync/theme_host.h>

namespace crescent {

struct ThemeSyncPass;  // what one pass carries to the file sequence and back (theme_sync_host.cc)

class ThemeSyncHost {
 public:
  // How often the folder and the vault are looked at while sync is on, when nothing else asks for it (Look: the browser asks when the config folder's watcher
  // sees a change). While it is off nothing runs by itself.
  static constexpr base::TimeDelta kLookEvery = base::Seconds(30);
  // How soon after a command the Hub took.
  static constexpr base::TimeDelta kLookAfterCommand = base::Seconds(1);
  // How often the place is asked again while the first pass after a Move waits for a pull (a joined computer pulls every ten seconds).
  static constexpr base::TimeDelta kLookWhilePullWaits = base::Seconds(5);
  // A pass that has had no answer for this long is given up.
  static constexpr base::TimeDelta kPassTimeout = base::Minutes(2);

  // Where this computer stands. Asked before each look and again before each change.
  struct Place {
    bool on = false;         // the [sync] themes switch
    // "Sync my customizations" is on. With the themes switch off, a pass then does the account link's part alone (adopts, refreshes and judges it, for entry_sync_host.h) and stops
    // before any theme is read, sent or written: this host is the one that keeps the link.
    bool link_on = false;
    bool available = false;  // a personal Hub runs here, or this computer has joined one, and this run may write the config folder
    bool held = false;       // the Hub is being moved: nothing is read, written or sent
    // A joined computer plans from what it last pulled (the replica's copy of the vault), and says when that pull was ASKED of the Hub. The first pass after a Move plans only
    // from a pull that began after the owner was stored (finding 4 of the second review, and finding 1 of the third: a copy is as old as the question that fetched it, not as old
    // as the callback that ran later); until then the place is held. The Hub's own computer reads its vault itself: nothing to wait for.
    bool joined = false;
    base::Time pull_started;  // joined only: when the last pull that finished was asked; null when none did
  };
  // The place of the Hub on this computer (design 5.1, finding 5 of the second review): a Hub that is being turned off (`stopping`: its stop is under way and the switch of
  // `kOn` is not cleared yet) is not there, so no Move can make it the owner of the themes and no pass runs against it.
  static Place HubPlace(bool on, bool running, bool stopping, bool move_hold) {
    Place place;
    place.on = on;
    place.available = running && !stopping;
    place.held = move_hold;
    return place;
  }
  // `done` gets the sync core's answer to `action` ("status", "themeRecords" or "command"), or "" when it could not be asked. It must not be run inside Run.
  using Call = base::RepeatingCallback<void(const std::string& action, const std::string& args, base::OnceCallback<void(std::string)> done)>;

  // Whose vault this computer's config folder syncs with (native/core/sync/config_link.h). The host asks it after the vault has answered `status` and, when no link is
  // stored, after the theme memory was read. A pass runs only under a link that reads back as stored; none given means no pass runs.
  struct Link {
    base::RepeatingCallback<sync::ConfigOwnerRead()> read;                      // the stored link (Local State crescent.config_sync)
    base::RepeatingCallback<bool(const sync::ConfigOwner&)> write;              // stores it and reads it back; false: it did not take
    // The Move's write (docs/plans/v0.2/sync-phase-1.md 5.1): stores the owner and tells, once the storage itself holds it (Local State's file read back, not only the value in
    // memory), whether it does: `true` only when the file holds exactly this owner. Anything else is `false`, and NOTHING is put back: what the in-memory value reads as after a
    // `false` is of no matter, because the host runs nothing on it for the rest of this run (move_unconfirmed_). The reply may come on a later task, never inside the call. Nothing
    // of the new owner's is taken in or sent before it says true; no answer is a refusal, not a wait for ever (the browser always answers).
    base::RepeatingCallback<void(const sync::ConfigOwner&, base::OnceCallback<void(bool)>)> write_durable;
    // The party that is open NOW: the account behind the pairing (or the Hub) in use and, where it can be told at once, its vault (empty where it cannot: the Hub's own
    // computer). A pass takes it once, with the vault `status` answered, and asks again before each later step (SameParty).
    base::RepeatingCallback<sync::ConfigParty()> party;
  };

  struct Options {
    base::RepeatingCallback<Place()> place;
    Call call;
    Link link;
    scoped_refptr<base::SequencedTaskRunner> file_runner;
    base::FilePath config_folder;
    base::FilePath defaults_folder;  // the shipped themes, which a theme may be based on
    base::FilePath memory_file;
    base::RepeatingClosure wrote_themes;  // the themes folder was changed by sync; may be null
  };

  struct View {
    bool on = false;
    bool link_on = false;  // Place::link_on: `link` and what follows it are told for that switch too
    bool available = false;
    sync::ThemeStandings standings;       // what to say of each theme
    std::vector<std::string> ask_delete;  // themes whose deletion waits for the person's answer
    std::string problem;                  // why nothing can be synced, in plain words
    // The last judgement of the link. kOther and kUnknown are a pause: nothing is read, sent or written (docs/plans/v0.2/sync-phase-1.md 4.3).
    sync::ConfigLinkState link = sync::ConfigLinkState::kNoParty;
    bool link_newer = false;      // kUnknown: the stored link was written by a later build
    std::string owner_account;    // the account the themes here sync with; empty when none or not known (an account id, never the email)
    std::string party_account;    // the account behind the vault in use now; empty for a Hub with no account
    std::string party_vault;      // the vault in use now (an opaque id, never an email); empty before one answered
    // A Move was tried and its notes could not be saved or the disk did not confirm that it holds the new owner: theme sync stays paused until Crescent is opened again, whatever
    // the link reads (5.1).
    bool move_unconfirmed = false;
    bool operator==(const View&) const = default;
  };

  explicit ThemeSyncHost(Options options);
  ThemeSyncHost(const ThemeSyncHost&) = delete;
  ThemeSyncHost& operator=(const ThemeSyncHost&) = delete;
  ~ThemeSyncHost();

  // Looks now, and from then on while sync is on.
  void Start();
  // Something may have changed, the switch included: looks now, or as soon as the pass under way is over. The switch must be told of at once (it is remembered
  // that sync was off, also if it is on again before a pass has seen it).
  void Look();
  // The person's answers to the question about deleting.
  void DeleteEverywhere(std::vector<std::string> ids);
  // "Delete everywhere" for the themes the question names now, however many it names when the button is pressed.
  base::RepeatingClosure DeleteEverywhereAnswer();
  void BringBack();
  // The party that is open may have changed (the browser tells: the open pairing changed, the Hub's owner changed). It is looked at now: a party that is not the one the
  // themes sync with disarms deletions at once (seeing it at all is the evidence), and a pass under way that was bound to another party is cancelled before its next write.
  void PartyMayHaveChanged();

  // The Move of docs/plans/v0.2/sync-phase-1.md 5.1: the question's dialog named `named`, and `Sync` was pressed. Everything is asked again NOW (the view may be older than the
  // switch, the stored link or the open party): the switch must be on, a Hub or pairing available and not being moved, the stored link must still pause under `named`, the party open
  // must still be it with its vault KNOWN and equal (a Hub's own computer cannot tell its vault at once: the Hub is asked for it first, and an answer that is not the vault named
  // refuses), and the stored link must not be one a later Crescent wrote (CheckMove). Otherwise nothing is written.
  // Then the notes forget the common ground FIRST: the pass under way is given up, and the notes on disk are saved with no base and no confirmed deletion (so no `mass_held`), on the
  // file sequence, and nothing else is written until that save has succeeded. With no common ground nothing can be deleted under ANY owner (a theme on both sides with other content
  // is DIFFERENT_THEME, a theme on one side only is added to the other), so whichever owner a restart finds on the disk, no edit is overwritten and nothing is deleted. If the notes
  // cannot be saved nothing else is written: no Move is made, and theme sync stops for the rest of this run as for a Move the disk did not confirm (kNotStored).
  // The owner is then written with Link::write_durable and nothing happens until the storage says it holds it: no pass starts, so no theme of the new party is taken into the folder
  // or the notes, and nothing is sent, on the strength of an owner that a restart could read as the old one. If it does not say so, nothing is put back: the host stops theme sync
  // for the rest of this run (kNotStored, move_unconfirmed_), and the next start judges whatever the disk holds. When it does say so, a pass is asked for once a pull that was asked
  // after the owner was stored has finished (a joined computer; Place::pull_started). The Move deletes nothing anywhere, and the first pass after a pause holds every deletion, so
  // both sides end with the union of their themes. `done` is told how it went (on the UI sequence; not at all when the host is gone).
  enum class MoveResult {
    kMoved,         // the owner is on disk and a pass is on its way
    kPartyChanged,  // not the party the dialog named, or not paused, or not available now, or a Move is under way or was not confirmed: no owner was written
    kNotStored,     // the notes could not be saved, or the disk did not confirm the owner: nothing was moved, and theme sync stays paused until Crescent is opened again
  };
  void MoveToParty(const sync::ConfigParty& named, base::OnceCallback<void(MoveResult)> done);

  const View& view() const { return view_; }
  base::CallbackListSubscription Subscribe(base::RepeatingClosure callback);
  bool busy() const { return busy_; }
  // A Move is under way, or one was not confirmed this run. The computer-record keeper shares this gate and runs no pass while it is true (a pass that started on the in-memory
  // owner would publish before the disk confirmed it, including when that confirmation then fails).
  bool MoveBlocks() const;
  // The first pass after a confirmed Move, on a joined computer, waits until a pull that was asked after the Move has finished. `place` is the one the caller already read.
  bool HoldsForFreshPull(const Place& place) const;

 private:
  // Whether something is still to be written for it: a task has it then, and OnTurnedOff follows.
  bool TurnOff(const Place& place);
  void OnTurnedOff(std::unique_ptr<ThemeSyncPass> pass);
  void OnStatus(int run, std::string answer);
  // The Move, in steps: the switch, the hub and the link are fine to begin (MovePlaceOk); the Hub's own vault is read where it cannot be told at once (OnMoveVault); the checks are
  // made with the vault known (BeginMove); the notes forget the common ground (OnMoveForgotten); the owner is written (OnMoveStored).
  bool MovePlaceOk(const Place& place, const sync::ConfigParty& named) const;
  void BeginMove(const sync::ConfigParty& named, const sync::ConfigParty& now, bool resume, base::OnceCallback<void(MoveResult)> done);
  void OnMoveVault(sync::ConfigParty named, std::string account, int ask, std::string answer);
  // The wait for that answer has the limit of a pass (kPassTimeout): a look after it ends the Move as kPartyChanged, and a late answer is not heard.
  void GiveUpMoveWait();
  void OnMoveForgotten(sync::ConfigParty named, sync::ConfigParty now, base::OnceCallback<void(MoveResult)> done, bool saved);
  void OnMoveStored(base::OnceCallback<void(MoveResult)> done, bool stored);
  // The place as the browser says it, and the wait for a pull that was asked after a Move (moved_at_).
  Place PlaceNow();
  // The link gate: judges whose vault the answer of `status` is, and goes on only when it is the one this computer's themes sync with.
  void Gate(bool adopted);
  // The party that is open now, and whether it is still the one this pass is bound to (party_).
  sync::ConfigParty CurrentParty() const;
  bool PartyChanged() const;
  // The pass ends at once and does nothing more; the next one judges again, soon.
  void EndAndLookSoon();
  // A party that is not the one the last pass was bound to, or not the stored owner, was seen (also one only glimpsed, or whose answer is dropped): deletions are disarmed.
  void SeeParty(const sync::ConfigParty& party);
  // Deletions are sent only inside an unbroken run of owner passes in this process (docs/plans/v0.2/sync-phase-1.md 4.3). Anything that breaks the run disarms; the next
  // pass that completes plans with every remembered theme held, and only the one after that may send a deletion.
  void Disarm();
  // The pass is given up: its flag is set (its file task writes nothing more), nothing more is sent, the notes are read again, deletions are disarmed, and the next look
  // comes soon.
  void AbandonPass();
  // As AbandonPass, for a pass that may have had commands acknowledged (`pass`).
  void AbandonPass(std::unique_ptr<ThemeSyncPass> pass);
  // The notes were saved of a command the vault acknowledged (RecordSentOnFiles), or could not be.
  void OnSentRecorded(std::unique_ptr<ThemeSyncPass> record);
  // A pass that planned with deletions armed, and a disarming since it began.
  bool Broken(const ThemeSyncPass& pass) const;
  // The flag of the pass under way is set (its party changed, or the run was broken).
  bool PassCancelled() const;
  void OnMemoryRead(std::unique_ptr<ThemeSyncPass> pass);
  void Proceed(sync::ConfigLinkState state, const sync::ConfigOwnerRead& owner, const sync::ConfigParty& party);
  void Pause(sync::ConfigLinkState state, const sync::ConfigOwnerRead& owner, const sync::ConfigParty& party);
  void StopWithProblem(const char* problem);
  void OnFlushed(int run, std::string answer);
  void OnRecords(int run, std::string answer);
  void OnPlanned(std::unique_ptr<ThemeSyncPass> pass);
  void RunCommands(std::unique_ptr<ThemeSyncPass> pass);
  void OnCommand(std::unique_ptr<ThemeSyncPass> pass, std::string answer);
  void Save(std::unique_ptr<ThemeSyncPass> pass);
  void OnSaved(std::unique_ptr<ThemeSyncPass> pass);
  std::unique_ptr<ThemeSyncPass> NewPass();
  // `completed`: only the final save of a pass (OnSaved); any other end disarms.
  void End(bool completed = false);
  // Off, unavailable or held now; any of these disarms. (For a `link_only_` pass, off is both switches off.)
  bool Stopped();
  void Show(View view);

  Options options_;
  View view_;
  base::RepeatingClosureList subscribers_;
  // Kept between passes; a pass takes copies to the file sequence and gives them back.
  sync::ThemeMemory memory_;
  sync::ThemeMemory saved_;  // as it is on disk
  bool loaded_ = false;
  sync::ThemeQuietTime quiet_;
  sync::ThemeRetries retries_;
  // How often sync was seen off, and how much of that a finished pass has taken into account: the next one must not delete anything (TurnOffThemeMemory).
  int offs_ = 0;
  int offs_applied_ = 0;
  // The person's answer, until a pass has taken it.
  std::set<std::string> confirm_;
  bool refuse_ = false;
  bool busy_ = false;
  bool again_ = false;
  int run_ = 0;  // answers of a pass given up are not heard
  std::string vault_, device_;
  // The party this pass is bound to: the account open when `status` was asked and answered, with the vault that answered (one moment, never combined from two).
  sync::ConfigParty asked_party_, party_;
  // Deletions are armed only inside an unbroken run of owner passes in this process: false at the start, false after anything that breaks the run, true after a completed
  // pass that planned with every theme held. Never kept on disk. `disarms_` counts the breaks, so that a pass can tell that one happened while it ran.
  bool armed_ = false;
  int disarms_ = 0;
  // One per pass, shared with its file task. Set by the UI sequence when the party changed, and when the pass is abandoned or given up: the file sequence checks it before
  // each write of the pass and does nothing more once it is set. A later pass has its own.
  scoped_refptr<base::RefCountedData<std::atomic<bool>>> cancel_;
  bool bound_ = false;  // party_ is the party of the pass under way
  bool link_only_ = false;  // that pass was begun with the themes switch off, for Place::link_on: it ends after the gate
  bool queued_ = false;      // `status` said that something waits in the replica's queue: this pass flushes it first
  // A Move is waiting for the storage to say it holds the new owner: no pass starts and none goes past the gate meanwhile (in memory only).
  bool moving_ = false;
  // `moving_` while the vault open now is being asked for (OnMoveVault): which question it is (an answer to an earlier one is ignored), when it was asked, and the dialog's answer.
  bool awaiting_move_vault_ = false;
  int move_asks_ = 0;
  base::TimeTicks move_asked_at_;
  base::OnceCallback<void(MoveResult)> move_vault_done_;
  // A Move was tried and the storage did not say it holds the owner (in memory only, for the rest of this run): every pass stops at the gate as paused, whatever the link reads,
  // and nothing is adopted, taken in, saved in the notes or sent until Crescent is started again, which judges the owner the disk has. Nothing is put back in memory, because
  // nothing runs on the in-memory value any more.
  bool move_unconfirmed_ = false;
  // When the Move was confirmed (in memory only): a joined computer plans nothing until a pull that was ASKED after that has finished (PlaceNow). Null: no Move to wait after.
  base::Time moved_at_;
  bool waiting_for_pull_ = false;  // the last PlaceNow held the place for that
  base::TimeTicks started_;
  base::RepeatingTimer timer_;
  base::OneShotTimer soon_;  // after a command the Hub took
  base::OneShotTimer due_;   // when a quiet time or a retry ends
  base::WeakPtrFactory<ThemeSyncHost> weak_{this};
};

}  // namespace crescent

#endif  // CRESCENT_THEME_SYNC_HOST_H_
