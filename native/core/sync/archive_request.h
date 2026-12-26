// Copyright 2026 Crescent Authors. MIT License.
// Archive requests (SPEC 6.14): a person asks, on one computer, that a tab open on another be archived there. Nobody writes another computer's tab; the request is a record of the `settings`
// collection, and the computer that has the tab (the holder) archives it itself, or says why not. This file holds the pure parts: the records and how they are read, which ops a joined
// computer may send for them, what the holder does with a request, what the computer that asked does with the answer, and what each remembers on disk. The browser finds the tab, closes it
// and shows the rows (chromium/crescent/archive_elsewhere.cc).
//
// Nothing here throws, for hosts that cannot unwind: what cannot be made or read is empty or false.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/sync/crypto.h"
#include "native/core/sync/json.h"
#include "native/core/sync/model.h"
#include "native/core/sync/replica.h"

namespace crescent::sync {

inline constexpr char kArchiveRequestPrefix[] = "closetab.";
inline constexpr char kArchiveCanPrefix[] = "closetab.can.";
inline constexpr char kArchiveRequestActor[] = "archive-request";
inline constexpr size_t kMaxOpenArchiveRequests = 100;
inline constexpr size_t kMaxArchiveCommandOps = 64;
inline constexpr size_t kMaxArchiveValueBytes = 4096;
inline constexpr int64_t kArchiveHourMs = 60LL * 60 * 1000;
inline constexpr int64_t kArchiveDayMs = 24 * kArchiveHourMs;
inline constexpr int64_t kArchiveRequestAgeMs = 7 * kArchiveDayMs;   // an older request is dropped by both
inline constexpr int64_t kArchiveSkewMs = kArchiveHourMs;            // what two clocks may differ by
inline constexpr int64_t kArchiveClockMs = 10 * 60 * 1000;           // what two computers that sync may differ by: each is at most five minutes from the Hub's clock (SPEC 10.1)
inline constexpr int64_t kArchiveSilentMs = 14 * kArchiveDayMs;      // a computer that has not said for this long that it can do it is not asked
inline constexpr int64_t kArchiveRenewMs = 3 * kArchiveDayMs;        // how often it says so
inline constexpr int64_t kArchiveUsedMs = 5 * 60 * 1000;             // a tab used this recently is not closed
inline constexpr int64_t kArchiveFrontMs = 30 * 60 * 1000;           // nor one in front on a screen that is on and unlocked
inline constexpr int64_t kArchiveDeadMs = 30 * kArchiveDayMs;        // what nobody is left to clean up goes after this
inline constexpr int64_t kArchiveForgetMs = 8 * kArchiveDayMs;       // handled keys and left-over records go after this: a request is dead by then on any clock
inline constexpr int64_t kArchiveMissingMs = 3 * 60 * 1000;          // a row that is still gone at a complete read this long after the first is gone
inline constexpr int64_t kArchiveClosingMs = 30 * 1000;              // a tab that is still there this long after it was closed stays

// ---- The records ----

struct ArchiveRequest {
  std::string key, tab, holder, url_hash, asked_by;
  int64_t at = 0;
  std::string answer;  // "" while it is open, "done" or "refused:<why>" (a word this version does not know reads as "refused:kept")
  bool operator==(const ArchiveRequest&) const = default;
};
enum class ArchiveRead { kBroken, kNewer, kOpen, kAnswered };

std::string ArchiveUrlHash(const Crypto& crypto, std::string_view url);
// The key of a request, made from its other members.
std::string ArchiveRequestKey(const Crypto& crypto, const ArchiveRequest& request);
ArchiveRequest MakeArchiveRequest(const Crypto& crypto, const std::string& tab, const std::string& holder, const std::string& url, const std::string& asked_by, int64_t at);
bool IsArchiveRequestKey(std::string_view key);
std::string ArchiveCanKey(std::string_view device);
// What the value under `key` is; `out` is filled for an open and an answered one.
ArchiveRead ReadArchiveRequest(const Crypto& crypto, const std::string& key, const Json& value, ArchiveRequest* out);
// The time in a `closetab.can` value, 0 when it is not one.
int64_t ReadArchiveCan(const Json& value);
bool ArchiveRequestInDate(int64_t at, int64_t now);
bool ArchiveMayBeAsked(int64_t can_at, int64_t now);

// What the `archiveRecords` action of DesktopHub and DesktopReplica answers, from the confirmed state: {"ok":true,"vault":<its id>,"device":<this one>,"members":[..],"records":{key:value},
// "queued":[key] (what a waiting command of this computer's writes or deletes),"deleting":[key] (those whose last waiting op is a delete),"tabs":[[tab, <the Profile it is in>, <the device that has it open>]] (for the tabs that requests name; both ""
// for one that is there but is nobody's open tab, such as a pin),"names":{device:<what it calls itself>}}.
Json ArchiveRecordsAnswer(const State& confirmed, const std::vector<Replica::Pending>& waiting, const std::string& vault, const std::string& self, Json members);
// Whether the joined computer `self` may send these ops (SPEC 6.14). DesktopReplica's guard (queue and send) uses it.
bool ArchiveOpsAllowed(const Crypto& crypto, const Json& ops, const std::string& self);

struct ArchiveRow {
  std::string profile, holder;  // "" for a tab that is there but is nobody's open tab
  bool operator==(const ArchiveRow&) const = default;
};
struct ArchiveRecords {
  std::string vault, self;
  std::set<std::string> members;  // the other active members
  std::map<std::string, ArchiveRequest> requests;
  std::map<std::string, int64_t> can;  // device -> when it last said so
  std::set<std::string> queued, deleting;
  std::map<std::string, ArchiveRow> tabs;
  std::map<std::string, std::string> names;
  std::set<std::string> broken;  // keys of records of these shapes that are none (never of a later format)
};
bool ReadArchiveRecords(const Crypto& crypto, const std::string& answer, ArchiveRecords* out);

// ---- The computer that has the tab ----

// The safety rules of the holder, all on. A test takes one out to show that a scenario needs it.
struct ArchiveRules {
  bool member = true, age = true, handled = true, fresh = true, ready = true, one = true, pin = true, split = true, address = true, lose = true, since = true, used = true;
};
// What this computer has of the tab a request names. `ready`: its Profile has a window here and all its tabs are there. `count`: how many tabs of the browser have the id; the rest is about
// the one that has it. `url`: the address this computer publishes for it. `lose`: why closing it would lose something ("unsaved", "busy", "loaded"), "" for nothing. `used_at`: when it was last
// used, or taken back out of the Archive (now, when that is not known).
struct ArchiveTab {
  bool ready = false;
  int count = 0;
  bool pinned = false, split = false, today = false;
  std::string url;
  bool archivable = false;
  std::string lose;
  bool used_lately = false;
  int64_t used_at = 0;
};
// "" (nothing, ever), "wait", "archive", or the answer "refused:<why>".
std::string ArchiveHolderStep(const Crypto& crypto, const ArchiveRequest& request, const ArchiveRecords& records, int64_t now, bool handled, bool fresh, const ArchiveTab& tab, const ArchiveRules& rules = {});

// What the holder keeps of a request it acted on. `answer` "" while the tab is being closed: written to disk before the tab is touched.
struct ArchiveHandled {
  ArchiveRequest request;
  int64_t began = 0;
  bool sent = false;  // the answer is on its way
  bool operator==(const ArchiveHandled&) const = default;
};
// What the one who asked keeps: what the row said, so that the answer can be told and the page listed in the Archive here.
struct ArchiveAsked {
  ArchiveRequest request;  // `answer`: once it is known, until it has been told and the page is in the Archive here
  std::string title, url, name, folder, space;  // `name`: the other computer's; `folder` and `space`: where the row was
  // Taken back. A request of another computer's that was taken back here is kept too, with nothing but this: the deletion is planned again until the record is gone.
  bool undone = false;
  // It was queued. A request that was not may be made again: its command's id is made from its key, and the sync core makes no command twice, so one that had left is not (ArchiveAskCommand).
  bool sent = false;
  bool operator==(const ArchiveAsked&) const = default;
};
struct ArchiveMemory {
  std::map<std::string, ArchiveHandled> handled;
  std::map<std::string, ArchiveAsked> asked;
  std::map<std::string, int64_t> broken;  // broken records of the vault: when this computer first saw each
  std::map<std::string, int64_t> missing;  // open requests of this computer's whose tab has no row: since when
  bool damaged = false;  // there was a memory and it could not be read: what was handled is not known, so nothing that is open now is acted on
  bool operator==(const ArchiveMemory&) const = default;
};
std::string WriteArchiveMemory(const ArchiveMemory& memory);
// "" is an empty memory; anything else that is not one is a damaged one.
ArchiveMemory ReadArchiveMemory(const Crypto& crypto, const std::string& text);
// Without what no request can need any more: nothing about a request is kept for longer than kArchiveForgetMs after it was made, told or not.
ArchiveMemory PruneArchiveMemory(ArchiveMemory memory, int64_t now);

struct ArchiveHolderPlan {
  std::vector<ArchiveRequest> look;        // open requests to decide, oldest first
  std::vector<ArchiveRequest> unfinished;  // begun, with no answer yet: the tab is looked for again
  std::vector<ArchiveRequest> answer;      // to put, with their answer
  std::vector<std::string> remove;         // left-over records to delete
  std::vector<std::string> forget;         // handled keys that no request can use any more
  std::vector<std::string> settled;        // nobody is left to tell: refused, and the request is gone; or this computer is another device now
};
ArchiveHolderPlan PlanArchiveHolder(const ArchiveRecords& records, const ArchiveMemory& memory, int64_t now, const ArchiveRules& rules = {});
// The memory to go on with after a damaged one: every request that is open for this computer counts as handled, and is answered with "refused:kept".
ArchiveMemory RecoverArchiveMemory(const ArchiveRecords& records, int64_t now);
// What became of a tab that was closed at `began`: "done", "refused:kept", or "" (looked at again later).
std::string ArchiveOutcome(const ArchiveTab& tab, int64_t began, int64_t now);

// ---- The computer that asked ----

struct ArchiveAskerPlan {
  std::vector<ArchiveRequest> told;  // answers to requests of this computer's, to remember and then delete; "refused:late" stands for one that got none in 7 days
  std::vector<std::string> remove;   // records to delete with nothing to say, and those taken back that are still there
  std::vector<std::string> forget;   // requests remembered here that nothing can come of any more
  std::vector<std::string> taken_back;  // gone from the vault with no answer, so taken back on another computer: to be marked as undone. Never an answer; but a late "done" is told
  // Open requests of this computer's whose tab was no open tab of the holder at two complete reads, kArchiveMissingMs apart: without a row nobody could take them back. Their `answer` is
  // "refused:unlisted" (never written to the vault). They are to be marked as taken back and deleted; the holder may still say that it was quicker.
  std::vector<ArchiveRequest> withdraw;
  std::map<std::string, int64_t> missing;  // the memory of those without a row, as it is now
  std::vector<std::string> seen;           // requests that turn out to have been queued
  std::vector<ArchiveRequest> resend;      // as far as is known they never left this computer (it quit at that moment): ArchiveAskCommand again
  bool pull = false;  // a row is to be looked for, but the records were not read right after a pull: read again
};
// `sending`: keys whose command has not been answered by the sync core yet. `fresh`: the records were read right after a pull that reached the end of the journal.
ArchiveAskerPlan PlanArchiveAsker(const ArchiveRecords& records, const ArchiveMemory& memory, const std::set<std::string>& sending, bool fresh, int64_t now);

// ---- Any computer that does this ----

// Records nobody is left to clean up (SPEC 6.14), and `broken`: the memory of broken records as it is now.
struct ArchiveDeadPlan {
  std::vector<std::string> remove;
  std::map<std::string, int64_t> broken;
};
ArchiveDeadPlan PlanArchiveDead(const ArchiveRecords& records, const ArchiveMemory& memory, int64_t now);

enum class ArchiveOffer { kNone, kAsk, kWaiting };
// What a row of another computer's tab offers. `silent`: its computer is marked as not heard of for 14 days.
ArchiveOffer ArchiveOfferOf(const ArchiveRecords& records, const ArchiveMemory& memory, const std::string& holder, const std::string& tab, bool silent, int64_t now);
// The keys of the open requests for `tab` (what Undo deletes).
std::vector<std::string> OpenArchiveRequests(const ArchiveRecords& records, const ArchiveMemory& memory, const std::string& tab, int64_t now);

// ---- Commands: the arguments of the `command` action ----

// A new request, under a command id made from its key: however often it is sent, on this computer it is made once (SPEC 6.6a, 6.14).
std::string ArchiveAskCommand(const ArchiveRequest& request);
// Undo of a request made on this computer, before its deletion: a deletion under the request's own command id. When the request was never queued it takes that id, so that the request cannot be made
// afterwards; when it was, this is not made (SPEC 6.14).
std::string ArchiveNeverCommand(const ArchiveRequest& request);
std::string ArchivePutCommand(const std::vector<ArchiveRequest>& requests, int64_t now);  // open ones, or answered ones
std::string ArchiveCanCommand(const std::string& self, int64_t now);
std::string ArchiveDeleteCommand(const std::vector<std::string>& keys);

}  // namespace crescent::sync
