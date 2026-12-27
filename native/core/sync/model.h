// Copyright 2026 Crescent Authors. MIT License.
// The reducer of protocol v2 (SPEC 6): a replicated tree of Profiles, Spaces, folders, pins, splits and Today tabs
// plus keyed collections. Pure: no I/O, no clocks, no randomness. packages/protocol/src/model.mjs is the reference;
// vectors/reducer.json and vectors/rebase.json hold both to the same results.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "native/core/sync/json.h"

namespace crescent::sync {

struct WriteStamp {
  int64_t seq = 0;
  std::string device;
  bool set = false;
};

struct Node {
  std::string id, type, parent, pos;
  std::optional<Json> meta, content, layout, capture;  // capture: a pin's or tab's snapshot (SPEC 6.9, reader version 3)
  // held {device, at?}: a tab directly under today:<space> that is a device's open tab (SPEC 6.10, reader version 4). Only the reducer writes it: the device comes
  // from the envelope and `at` from the command; no op can carry it. It is part of the placement and content, so it has no write stamp of its own.
  std::optional<Json> held;
  WriteStamp writes[5];  // placement, meta, content, layout, capture (conflict detection only; never serialized)
  int64_t size = 0;      // the node's share of State::bytes (SPEC 6.8); not serialized
};

// The sealed file a node names: its capture's hash (SPEC 6.9), "" when it has none. A node names a file in this one way (SPEC 8.8), so the desktop Hub's sweep and a member's report to the
// hosted vault both read it here; a new way to name one has to raise the reader version.
std::string NamedFile(const Node& node);

struct CollectionRecord {
  Json value;
  std::string scope;  // "", "all" or "phones"
  int64_t seq = 0;
  std::string device;
  int64_t size = 0;   // this record's share of State::bytes
};

struct Conflict {
  int64_t seq = 0;
  std::string command;
  int op = 0;
  std::string code;
  std::vector<std::pair<std::string, Json>> extra;
};

struct State {
  std::map<std::string, Node> nodes;
  std::map<std::string, std::map<std::string, CollectionRecord>> collections;
  std::set<std::string> tombstones;
  std::vector<Conflict> conflicts;
  int64_t last_seq = 0;
  int64_t bytes = 0;  // an upper bound of the serialized state, kept incrementally (SPEC 6.8)
};

// The reader version this reducer implements: 3 adds captures (SPEC 6.9), 4 adds each device's open tabs and device labels (6.10). A command that uses them
// carries that minReaderVersion; inside a command marked lower they are what an older reader makes of them (an unknown op, an invalid op), so every replica
// applies the same thing.
constexpr int64_t kReaderVersion = 4;
// A sealed file on the Hub (SPEC 8.8) and so a capture's `bytes`: at most 12 MiB.
constexpr int64_t kBlobBytes = 12 * 1024 * 1024;
constexpr int64_t kStateBudget = 16 * 1024 * 1024;
// Split normalization runs after a command's ops and can take the state past the budget by less than this; a serialized state is valid up to the sum.
constexpr int64_t kStateSlack = 512 * 1024;
constexpr int kValueDepth = 60;
constexpr int kSplitDepth = 2;
// A device's open tabs (SPEC 6.10): per device at most this many in one Space, in all, and in node bytes (6.8); a device label's name is at most this many bytes.
// packages/protocol/vectors/open-tabs.json `limits` holds the same numbers.
constexpr size_t kHeldPerSpace = 200;
constexpr size_t kHeldPerDevice = 500;
constexpr int64_t kHeldBytesPerDevice = 256 * 1024;
constexpr size_t kDeviceName = 64;
// Recomputes State::bytes (and every size) from scratch; LoadState calls it.
void Measure(State* state);

struct ApplyContext {
  int64_t seq = 0;
  std::string device;
  int64_t base_seq = 0;
  bool track = true;  // record the conflict log
  int64_t min_reader_version = 2;  // the entry's minReaderVersion: captures count only at 3 or more, open tabs and device labels only at 4 or more
};

// What the reducer itself did, for a reader that must not work it out again (C++ only; the JS reference has none). Handed to ApplyCommand, it is called for each node an ACCEPTED op
// changed (an op the reducer refused reports nothing), right after that op applied, and for each node the reducer's own split normalization (SPEC 6.5) changed, after it: `state` is the tree
// as it stands at that moment, `change` says what happened to the node. It is a complete record of what happens to nodes: every accepted change of a node's place, type, meta, content,
// layout, capture or holder (SPEC 6.10) is reported, by the op that made it or by the normalization that followed, once per change and in the order the reducer made them; an op that
// leaves a node as it was reports nothing. A node that left the tree (a purge, `tab.close`, `tab.forget`) is reported with `removed`, after it left, and is no longer in `state`. A node
// moved with what it holds (a folder, a split) is reported alone for its place: what is inside it did not change place relative to it (but a page inside a split that took another kind of
// parent changed its type, and is reported for that). (Collections are not nodes: the observer says nothing of them.)
struct ApplyObserver {
  struct Change {
    std::string id;
    bool created = false;                                    // the op made the node
    bool removed = false;                                    // the node left the tree
    bool placement = false, capture = false, held = false;  // what changed (`created` counts as all that it has); `held`: it became, or stopped being, an open tab
    std::string was_parent, was_pos;                         // where it was before a change of placement (empty when `created`)
    bool type = false;                                       // a page became a pin or a tab (the kind of its new parent says which)
    bool meta = false, content = false, layout = false;      // the node's meta (a Profile, a Space, a folder), content (a pin, a tab) or layout (a split) changed
    bool holder = false;                                     // it was an open tab and still is, and what says who holds it, and since when (`held.at`), changed
    std::string closed_by = {};                              // with `removed`: the device that closed this open tab of its own (tab.close); empty for a purge and a tab.forget
  };
  std::function<void(const State& state, const Change& change)> changed;
};

// Applies one command (already parsed) at its place in the Hub's order. Never throws for an op that cannot apply. `observer`: see ApplyObserver; none by default.
void ApplyCommand(State* state, const Json& command, const ApplyContext& context, const ApplyObserver* observer = nullptr);
bool ValidateCommand(const Json& command);
// The ops of a command a device is about to author: every one well formed and of a kind this version knows. (The reducer is more tolerant of the ops it replays.)
bool ValidateAuthoredOps(const Json& command);
// nullptr, "INVALID_OP" or "UNKNOWN_OP" for one op, with no state, as a reader of `reader_version` reads it (captures need 3; hold, tab.close, tab.forget and
// the `devices` collection need 4). That `hold` needs a device to hold the tab is a rule of the reducer, which knows the envelope's device.
const char* CheckOpShape(const Json& op, int64_t reader_version = kReaderVersion);
// The reader version a command needs: 4 when it uses open tabs or device labels (a `hold` flag, tab.close, tab.forget, or an op on the `devices` collection),
// 3 when it uses captures (node.setCapture, or a create that carries one), else 2. A device seals it as the minimum.
int64_t RequiredReaderVersion(const Json& command);
// The reader version a serialized state needs: 4 when a node carries `held` or a device has a label, 3 when a node carries a capture, else 2. A snapshot is
// sealed with it at least, and one that understates it is refused when opened (BAD_SNAPSHOT), so an older reader never installs what it would drop.
int64_t RequiredStateReaderVersion(const Json& state);
// A capture group (SPEC 6.9): {hash, bytes, key, capturedAt, mode}.
bool ValidCapture(const Json* capture);
// A device's open tab (SPEC 6.10): {device, at?}.
bool ValidHeld(const Json* held);
// A device's own label, the value of a `devices` record (SPEC 6.10): {name (1-64 bytes), platform? (^[a-z0-9]{1,32}$)}.
bool ValidDeviceRecord(const Json* value);

// Serialized state (SPEC 6.7) and its hash (hex SHA-256 of the canonical text; the caller supplies the digest).
Json SerializeState(const State& state);
// A signature says who wrote a snapshot, not that it serialized valid state: check the shape first (throws ProtocolError BAD_SNAPSHOT). LoadState calls it.
void ValidateSerializedState(const Json& serialized);
State LoadState(const Json& serialized, int64_t up_to);
// Children of a container in order (by pos, then id).
std::vector<const Node*> Children(const State& state, const std::string& parent);
// Integer weights summing to 10000 by largest remainder (SPEC 6.5).
std::vector<int64_t> NormalizeRatios(const std::vector<int64_t>& ratios, size_t count);

}  // namespace crescent::sync
