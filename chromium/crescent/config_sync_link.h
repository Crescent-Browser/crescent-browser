// Copyright 2026 Crescent Authors. MIT License.
// Config sync's link in the browser (docs/plans/v0.2/sync-phase-1.md 3.4, PR 6): keeps this computer's own `dev.<device id>` record right (SPEC 6.13) and reads the records of the
// other computers of the vault. It knows nothing of how this computer reaches the vault, which link is stored or which switches are on: the browser says that (config_sync_glue.h) and
// theme_sync_smoke.cc says it for a test. Lives on the UI sequence. It writes nothing but that one record; theme sync (theme_sync_host.h) does the rest.
//
// When it looks: at the first pass after the browser starts (Start), when a switch changes or the stored link changes (Look: the browser tells, as it tells the theme host), and
// from then on every kLookEvery while a switch is on, so the list of computers stays fresh. A pass that could not go on (no Hub here, one that is being moved, a vault that did not
// answer, a command the Hub refused, an acknowledged write that did not appear) is tried again after a wait that doubles up to kLongestRetry. That wait starts again when a switch,
// the link or the party changes, when a Move has finished, or when a flush is answered: the acknowledgement of a write does not clear it, a pass that reads the row back does. A pass
// whose answer never comes is retired after kPassTimeout, and the late answer is not heard.
//
// When it writes (design 3.4, "Who writes"): the link is in force (JudgeConfigLink says kSame or kSameNewVault for the vault that answered) and either a switch is on or the vault
// already holds this computer's live record; only when the record would differ (sync::WantedDevRecord); never while a command of its own for the key waits in the queue (what does
// wait is flushed, pinned to that vault, the way theme sync flushes). Never while a Move is running or was not confirmed (move_blocked), and not while the place is held. The party
// is taken before `status` is asked and checked against the answer and against the party open when it arrives; the place is checked again before every later request and before the
// write. The row's added cost is checked against the state budget first; a replacement that costs no more than the row held is sent even when the state is already over the budget.
// The command names the row it was planned from, and the core refuses it if that row changed.
#ifndef CRESCENT_CONFIG_SYNC_LINK_H_
#define CRESCENT_CONFIG_SYNC_LINK_H_

#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>

#include "base/callback_list.h"
#include "base/functional/callback.h"
#include "base/memory/weak_ptr.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "crescent/theme_sync_host.h"
#include <native/core/sync/config_link.h>
#include <native/core/sync/dev_record.h>

namespace crescent {

class ConfigSyncLink {
 public:
  // How often the vault is looked at while a switch is on, when nothing else asks for it.
  static constexpr base::TimeDelta kLookEvery = base::Minutes(5);
  // How soon after the record was written: the pass that reads it back and fills the list.
  static constexpr base::TimeDelta kLookAfterWrite = base::Seconds(1);
  // The wait after a pass that could not go on, and the longest it grows to.
  static constexpr base::TimeDelta kFirstRetry = base::Seconds(30);
  static constexpr base::TimeDelta kLongestRetry = base::Minutes(10);
  // A pass that has had no answer for this long is retired. The same limit a theme-sync pass uses.
  static constexpr base::TimeDelta kPassTimeout = base::Minutes(2);

  struct Options {
    // As ThemeSyncHost's: the vault's answer to "status", "configRecords" and "command" (never inside the call).
    ThemeSyncHost::Call call;
    // Where this computer stands (`available`, `held`; `on` is not used here: `switches` says which switches are on).
    base::RepeatingCallback<ThemeSyncHost::Place()> place;
    base::RepeatingCallback<sync::ConfigOwnerRead()> read_link;  // the stored link (Local State crescent.config_sync)
    base::RepeatingCallback<sync::ConfigParty()> party;           // the party open now (config_sync_glue.h PartyNow)
    base::RepeatingCallback<std::set<std::string>()> switches;    // the sync switches that are on here, by name ("themes")
    // This computer's operating system and shown name (RecordName), asked at each pass: a computer the person renames corrects its record at the next one.
    base::RepeatingCallback<sync::DevIdentity()> identity;
    // True while a Move is running or was not confirmed this run (ThemeSyncHost::MoveBlocks). Null when the caller has no Move. No pass runs while it is true, and one that is
    // already running is retired when it next looks.
    base::RepeatingCallback<bool()> move_blocked;
  };

  explicit ConfigSyncLink(Options options);
  ConfigSyncLink(const ConfigSyncLink&) = delete;
  ConfigSyncLink& operator=(const ConfigSyncLink&) = delete;
  ~ConfigSyncLink();

  // The first pass.
  void Start();
  // A switch, the stored link, the party or a finished Move: the wait starts again, and it looks now, or as soon as the pass under way is over.
  void Look();
  // A Move started: the pass under way is retired, so its answer is not heard and it sends nothing. The next Look runs only once the Move no longer blocks.
  void Cancel();

  // The computers of the vault that have a valid record and are active members, this one's included, by device id; empty while the link is not in force or nothing was read.
  const std::map<std::string, sync::DevRecord>& devices() const { return devices_; }
  base::CallbackListSubscription Subscribe(base::RepeatingClosure callback);
  // This computer's own device id as the vault last said it; empty before it did.
  const std::string& device() const { return device_; }
  bool busy() const { return busy_; }

  // The name this computer shows in the list, from what the person calls it. An "@" anywhere in the original text is "Computer" (an address whose "@" sits past 64 bytes must not
  // publish the text in front of it). Otherwise the device-name policy (hidden characters and line breaks dropped), then cut to what the record allows (64 bytes, at a code point),
  // and "Computer" when nothing is left.
  static std::string RecordName(std::string_view typed);

 private:
  // A timer. The wait is left as it is; Look clears it first.
  void Wake();
  void Begin();
  void OnStatus(int run, std::string answer);
  void OnRecords(int run, std::string answer);
  void OnFlushed(int run, std::string answer);
  void OnCommand(int run, sync::DevRecord wanted, std::string answer);
  // The pass is over. `retry`: it could not go on, so it is asked again after a wait that grows; otherwise the next look is the periodic one, if a switch is on.
  void End(bool retry);
  void SetDevices(std::map<std::string, sync::DevRecord> devices);
  // Whether the link still reads as in force for the vault this pass is bound to, and that vault is still the one open.
  bool StillInForce() const;
  // A Move blocks every pass.
  bool Blocked() const;
  // The place is there and not held (a Hub move, or the fresh pull after one).
  bool PlaceOpen() const;
  // Blocked, not open, or the link no longer in force: the list is cleared and the pass ends. True when the pass may ask the vault.
  bool GoOn(bool retry_when_held);
  // The answer to this pass's outstanding question is due within kPassTimeout. A late one is retired.
  void Arm();
  void Retire(int run);
  // The records question, pinned to the vault this pass is bound to.
  void AskRecords();

  Options options_;
  std::map<std::string, sync::DevRecord> devices_;
  base::RepeatingClosureList subscribers_;
  bool started_ = false;
  bool busy_ = false;
  bool again_ = false;
  int run_ = 0;  // answers of a pass given up are not heard
  std::string device_;
  sync::DevStatus status_;     // the answer of `status` that this pass is bound to
  sync::ConfigParty asked_;    // the party open when `status` was asked
  sync::ConfigParty bound_;    // the party of this pass: the account open when `status` answered, with the vault that answered, checked against `asked_`
  base::TimeDelta retry_wait_;
  base::TimeTicks asked_at_;   // when the outstanding question was asked
  bool flushed_ = false;       // this pass already flushed the queue
  std::optional<sync::DevRecord> awaiting_;  // a write the Hub acknowledged and the next pass must see
  base::OneShotTimer timer_;
  base::OneShotTimer watchdog_;
  base::WeakPtrFactory<ConfigSyncLink> weak_{this};
};

}  // namespace crescent

#endif  // CRESCENT_CONFIG_SYNC_LINK_H_
