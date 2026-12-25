// Copyright 2026 Crescent Authors. MIT License.
// A replica (SPEC 7): confirmed state at a cursor, pending local commands, rebase. Pure: it neither seals nor talks to a Hub.
#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "native/core/sync/json.h"
#include "native/core/sync/model.h"

namespace crescent::sync {

struct Blocked { int64_t seq = 0; std::string code; };

class Replica {
 public:
  // Returns the command of an envelope. Throws ProtocolError: UPDATE_REQUIRED, BAD_CIPHERTEXT or BAD_SIGNATURE stop the replica at that entry;
  // INVALID_COMMAND (authenticated, but the plaintext is not a valid command) consumes the seq and applies nothing, like any invalid command.
  using Opener = std::function<Json(const Json& envelope)>;
  // Installs a membership record; throws ProtocolError (with a code) when it must not be accepted: the replica stops there and the cursor does not pass it.
  using MemberFn = std::function<void(const Json& record, int64_t seq)>;
  // Told of each node of the confirmed tree that the entry at `seq` changed, as model.h's ApplyObserver reports it.
  using ChangeFn = std::function<void(int64_t seq, const State& state, const ApplyObserver::Change& change)>;
  // Told of each command before and after it is applied to the confirmed state (not of an entry that holds no valid command: it changes nothing).
  using CommandFn = std::function<void(const State& state, const Json& command, const ApplyContext& context, bool applied)>;

  // `allow_opened`: accept entries that carry an already-opened `command` (the rebase vectors do). A device syncing from a Hub must NOT: an opened entry
  // skips every signature, key and reader check. `local_ids`: command ids made on this device that survived a restart (persisted with the outbox).
  explicit Replica(std::string device, bool allow_opened = false, std::set<std::string> local_ids = {})
      : device_(std::move(device)), allow_opened_(allow_opened), local_ids_(std::move(local_ids)) {}
  void LoadSnapshot(const Json& state, int64_t up_to, int64_t min_reader_version = 2);

  // A local command: queued now, shown in view(). A command id already made on this device (pending or confirmed) is not made again; returns false then.
  bool Local(const Json& command);
  // Hub order. An entry is {seq, kind:"op", envelope}, {seq, kind:"member", record}, or already opened: {seq, device, baseSeq, command, minReaderVersion?}.
  // A pending command leaves the queue when an entry of THIS device carries its id.
  void Remote(const Json& entries, const Opener& open, const MemberFn& on_member = nullptr, const ChangeFn& on_change = nullptr,
              const CommandFn& on_command = nullptr);
  State View() const;

  void set_device(std::string device) { device_ = std::move(device); }  // the device id is known once the key is set
  int64_t cursor() const { return cursor_; }
  // The highest minReaderVersion of anything folded into the confirmed state; a snapshot written from it carries it (SPEC 3.5).
  int64_t reader_floor() const { return reader_floor_; }
  const State& confirmed() const { return confirmed_; }
  const std::optional<Blocked>& blocked() const { return blocked_; }
  struct Pending { Json command; int64_t base_seq = 0; };
  const std::vector<Pending>& pending() const { return pending_; }
  std::vector<Pending>& mutable_pending() { return pending_; }

 private:
  std::string device_;
  bool allow_opened_ = false;
  State confirmed_;
  int64_t cursor_ = 0;
  std::vector<Pending> pending_;
  std::set<std::string> local_ids_;
  int64_t reader_floor_ = 2;
  std::optional<Blocked> blocked_;
};

}  // namespace crescent::sync
