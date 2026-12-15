// Copyright 2026 Crescent Authors. MIT License.
// What a device does to join or rejoin (SPEC 8.5), verifying everything a Hub says rather than trusting it. packages/protocol/src/hubdriver.mjs
// (bootstrapClient) is the reference.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "native/core/sync/crypto.h"
#include "native/core/sync/json.h"
#include "native/core/sync/membership.h"
#include "native/core/sync/replica.h"

namespace crescent::sync {

// The two Hub calls a joining device needs; each answers {"ok":…} as in SPEC 8.
struct HubApi {
  std::function<Json()> bootstrap;
  std::function<Json(int64_t after, int64_t limit)> pull;
};
// A record the device already trusts (its own join record from pairing or restore): the chain must contain it at `index`.
struct Anchor { int64_t index = 0; std::string hash; };

struct Joined {
  bool ok = false;
  std::string error, message;          // when !ok: a protocol code (BAD_MEMBERSHIP, BAD_SIGNATURE, UPDATE_REQUIRED, …) or whatever the Hub answered
  std::unique_ptr<Replica> replica;    // when ok (it may be blocked at a bad entry)
  std::vector<Json> membership;        // the verified chain as of the end of the stream
  Json answer;                         // the Hub's error answer, when it refused
};

// `own` is this device's key (handle + public key). `anchor` is REQUIRED. The chain verifies from its first record and contains it; the vault keys come
// from wraps inside those verified records (never the Hub's `wraps`) plus `known_keys` (keys this device persisted itself, e.g. the founder's epoch-1 key,
// which no record wraps); a snapshot above `reader_version` is refused and must be signed by an ordinary member of the chain as of its checkpoint. Every
// journal entry must carry an envelope of this vault, sealed under the epoch current at that point of the stream, signed by an ordinary member that was
// active there, and be that member's next deviceSeq; every membership entry must extend the verified chain (one beyond the bootstrap copy is verified
// against the chain head and its key installed) — all before anything is applied.
Joined BootstrapClient(const Crypto& crypto, const HubApi& hub, const std::string& device, const KeyPair& own, int64_t reader_version, const Anchor& anchor,
                       const std::map<int64_t, Bytes>& known_keys = {});

}  // namespace crescent::sync
