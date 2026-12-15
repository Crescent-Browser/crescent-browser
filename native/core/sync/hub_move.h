// Copyright 2026 Crescent Authors. MIT License.
// Hub move records (SPEC 8.9; packages/protocol/src/hubmove.mjs is the reference): the signed hand-over of a vault's Hub from one member device to
// another. They are not membership records: they take no journal number and sit in a side list, bound to the chain by `membershipIndex` / `membershipHead`.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "native/core/sync/bytes.h"
#include "native/core/sync/crypto.h"
#include "native/core/sync/json.h"

namespace crescent::sync {

constexpr size_t kMaxHubMoves = 64;  // how many records a Hub keeps

struct HubMoveFields {
  std::string vault, prev, membership_head, move_id;
  int64_t index = 0, membership_index = 0, up_to = 0, epoch = 0;
  Bytes to_public_key;
};

// Signs a move with `signer`, the Hub being left (a planned move). `from` and `signer` are its device id.
Json MakeHubMove(const Crypto& crypto, const KeyPair& signer, const HubMoveFields& fields);
Bytes HubMoveSigningBytes(const Json& record);
// Hex SHA-256 of the record's CJSON, signature included.
std::string HubMoveHash(const Crypto& crypto, const Json& record);
// Throws BAD_HUB_MOVE.
void CheckHubMoveShape(const Crypto& crypto, const Json& record);

struct HubMoveAccepted {
  int64_t index = 0, up_to = 0, epoch = 0;
  std::string hash, to;
  Bytes hub_key;  // the last record's `toPublicKey`
};
// SPEC 8.9 "what a client checks", given the Hub's whole verified chain: `pinned` is the public key this device pinned, (`last_index`, `last_hash`) the last
// record it accepted (0 and 64 zeros for none). Throws ProtocolError(BAD_HUB_MOVE | NOT_THIS_HUB | HUB_REVOKED, or the chain's own codes).
HubMoveAccepted VerifyHubMoves(const Crypto& crypto, const std::vector<Json>& membership, const Bytes& pinned, int64_t last_index, const std::string& last_hash,
                               const std::vector<Json>& moves);

}  // namespace crescent::sync
