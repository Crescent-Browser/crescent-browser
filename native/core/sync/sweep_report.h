// Copyright 2026 Crescent Authors. MIT License.
// A member's part of the hosted vault's sweep of unused saved-page files (SPEC 8.8, "The hosted vault's sweep"). Crescent Cloud cannot read what names its files, so a member keeps a record of what
// each journal entry names, in the store and the transaction of its cursor, and now and then reports the stored files that nothing names. Everything here errs one way: a file that might be named is
// left out of the report, and when the record cannot say what was named, the report says so (touchedAll), which counts every file as named.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>

#include "native/core/sync/core.h"
#include "native/core/sync/hub.h"
#include "native/core/sync/hub_client.h"

namespace crescent::sync {

// A member whose record is incomplete reports only after it has seen the sweep stay due for this long (SPEC 8.8, duty (e)). Two looks further apart than the gap were not watching in between.
constexpr int64_t kSweepWatchMs = 18LL * 60 * 60 * 1000;
constexpr int64_t kSweepWatchGapMs = 4LL * 60 * 60 * 1000;
// When a round asks to be run again: while it watches; while the vault says a sweep is not due yet (never sooner than the floor); after something that passes (the replica is behind, or the vault
// went on while the report was made); after a failure to reach the vault; and after a refusal that lasts, or a report.
constexpr int64_t kSweepWatchLookMs = 3LL * 60 * 60 * 1000;
constexpr int64_t kSweepNotDueFloorMs = 2LL * 60 * 60 * 1000;
constexpr int64_t kSweepSoonMs = 15LL * 60 * 1000;
constexpr int64_t kSweepRetryMs = 60LL * 60 * 1000;
constexpr int64_t kSweepRestMs = 6LL * 60 * 60 * 1000;
// A report is at most this many bytes (the vault's limit); it lists the first unnamed files in hash order that fit.
constexpr size_t kSweepReportBytes = 4 * 1024 * 1024;
constexpr size_t kSweepListed = (kSweepReportBytes - 256) / (64 + 3);  // "hash",
// How much one round puts back of the files the vault has lost.
constexpr int kSweepPutBackFiles = 8;
constexpr size_t kSweepPutBackBytes = 32 * 1024 * 1024;

// The store spaces of the record: what entries named (hash -> the last entry that did), and its state: the journal it is of, the cursor it is complete from, the cursor it was saved at, and how long
// this member has watched the sweep stay due. Hashes of sealed files, which the vault has too: nothing secret.
constexpr char kSweepNamesSpace[] = "sweep.names";
constexpr char kSweepRecordSpace[] = "sweep.record";

class SweepRecord : public JournalRecord {
 public:
  void Changed(const Node& node, int64_t seq) override;
  void Applied(int64_t after, int64_t through) override;
  // Writes what was told since the last save. The record stays complete only when the cursor moved over entries it was told of: any other move (a bootstrap, a restore, another journal, a cursor that a
  // version without a record advanced, a store that lost the record) starts it again at the new cursor.
  void Save(Store& store, const std::string& journal, int64_t cursor) override;

 private:
  std::map<std::string, int64_t> named_;  // not saved yet
  int64_t after_ = -1, through_ = -1;     // the entries that were applied since the last save (-1: none)
};

// What one round works with, all of it used on the replica's own sequence.
struct SweepRoundInput {
  HubClient* client = nullptr;
  DeviceCore* core = nullptr;
  Store* store = nullptr;  // the replica's, where the record is
  int64_t now_ms = 0;
  // Sealed files this computer holds, or null: one that the tree names and the vault has lost is put back (SPEC 8.8).
  BlobStore* files = nullptr;
};

// One look at the vault's sweep, and the report when one is due and this member can make it. It asks the vault once when nothing is due. It applies nothing and sends no command, and it is safe
// to run again after a crash or a lost answer. {"ok":true,"reported":false,"reason":CODE,"againInMs":n}: the reason is "notDue", "moving", "behind", "blocked", "waiting" (watching before a report
// with touchedAll) or the vault's refusal. {"ok":true,"reported":true,"touchedAll":bool,"stored","named","unnamed","deleted","head","allNamed","putBack":n,"againInMs":n}: the vault's answer.
Json SweepRound(const SweepRoundInput& input);

}  // namespace crescent::sync
