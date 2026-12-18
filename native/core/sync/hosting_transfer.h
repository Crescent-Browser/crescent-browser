// Copyright 2026 Crescent Authors. MIT License.
// The signed records of a move of the whole Hub between a Personal Hub and Crescent Cloud (packages/protocol/src/hosting-transfer.mjs is the
// reference). A member device consents (`intent`), then the Hub being left and the Hub taking over sign with their transport keys. All three signatures
// over one payload make the `receipt`, and receipts chain. A `refusal` is Crescent Cloud's final word that it never commits one move.
// Everything here throws BAD_HOSTING_TRANSFER, or the membership chain's and the snapshot's own codes.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

#include "native/core/sync/bytes.h"
#include "native/core/sync/crypto.h"
#include "native/core/sync/json.h"
#include "native/core/sync/membership.h"

namespace crescent::sync {

constexpr size_t kMaxFollowedReceipts = 64;  // the most receipts one call follows: a longer history goes in batches

// Where a receipt chain stands. The default is a vault that has never changed hosting.
struct HostingPosition {
  int64_t index = 0;
  std::string hash = kZeroHash;
};
struct HostingPins { Bytes source, destination; };
struct HostingExpected {
  Bytes source, destination;  // the two transport keys the payload must name
  HostingPosition previous;
  Json known_membership = Json::MakeArray();  // records the caller already holds: the history offered must extend them
  int64_t minimum_head = 0;
};
struct HostingAccepted { int64_t index = 0; std::string hash; Bytes source, destination; };

// What a key that serves a vault signs to show the accounts service which account, on which installation, holds it: "crescent/v2/hosted-claim\0" and the CJSON of the three.
Bytes HostedClaimBytes(const std::string& account, const std::string& installation, const std::string& vault);
// Hex SHA-256 of the value's CJSON: what a receipt chain links by and what names a checkpoint.
std::string HostingTransferHash(const Crypto& crypto, const Json& value);
// `files`: [{hash, bytes}], strictly ascending by hash. Returns {hash, items, bytes}.
Json DescribeHostingInventory(const Crypto& crypto, const Json& files);
// `membership`: the chain's records. Returns {vault, head, epoch, membershipIndex, membershipHead, checkpoint}. The vault needs an active Recovery Kit.
Json DescribeHostingCheckpoint(const Crypto& crypto, const Json& membership, const Json& snapshot);

struct HostingIntentFields {
  Bytes source, destination;
  std::string member, move_id;
  KeyPair member_key;
  HostingPosition previous;
  Json membership, checkpoint, files;
};
Json AuthorizeHostingTransfer(const Crypto& crypto, const HostingIntentFields& fields);

HostingPins VerifyHostingIntent(const Crypto& crypto, const Json& intent, const Json& membership, const HostingExpected& expected);
HostingPins VerifyHostingOffer(const Crypto& crypto, const Json& offer, const Json& membership, const HostingExpected& expected);
// The Hub being left signs a verified intent. `expected.source` is taken from `source_key`.
Json OfferHostingTransfer(const Crypto& crypto, const Json& intent, const KeyPair& source_key, const Json& membership, HostingExpected expected);
// The Hub taking over signs a verified offer (an upload). `expected.destination` is taken from `destination_key`.
Json AcceptHostingTransfer(const Crypto& crypto, const Json& offer, const KeyPair& destination_key, const Json& membership, HostingExpected expected);
HostingAccepted VerifyHostingReceipt(const Crypto& crypto, const Json& receipt, const Json& membership, const HostingExpected& expected);
// What a receipt proves without its chain: its fields, its pins and both transport signatures.
HostingAccepted VerifyHostingReceiptAuthorities(const Crypto& crypto, const Json& receipt);
// A move home signs in the other order: the destination first ("ready", which opens nothing), the source last.
Json ReadyHostingTransfer(const Crypto& crypto, const Json& intent, const KeyPair& destination_key, const Json& membership, HostingExpected expected);
HostingPins VerifyHostingReady(const Crypto& crypto, const Json& ready, const Json& membership, const HostingExpected& expected);
Json SwitchHostingTransfer(const Crypto& crypto, const Json& ready, const KeyPair& source_key, const Json& membership, HostingExpected expected);

// `direction`: "to-cloud" or "to-personal". The authority is the hosting generation's transport key.
Json RefuseHostingTransfer(const Crypto& crypto, const std::string& vault, const std::string& move_id, const std::string& direction, const KeyPair& authority_key);
// Returns the payload. It must name exactly this vault, move, direction and authority.
Json VerifyHostingRefusal(const Crypto& crypto, const Json& refusal, const std::string& vault, const std::string& move_id, const std::string& direction, const Bytes& authority);

struct HostingFollowParams {
  Json receipts, membership;
  Bytes pinned;              // the authority the first receipt must leave
  HostingPosition previous;  // the last receipt already accepted
  Json known_membership = Json::MakeArray();
  int64_t minimum_head = 0;  // the newest head the caller holds: the chain may not end before it
  int64_t from_head = 0;     // the head of the receipt `previous` names: the first one followed may not go back before it
};
struct HostingFollowed { int64_t index = 0; std::string hash; Bytes hub_key; int64_t head = 0; };
HostingFollowed FollowHostingReceipts(const Crypto& crypto, const HostingFollowParams& params);

// For a device that follows the vault (a joined computer, a phone) after the whole Hub moved: where it is to look now, from the receipts alone.
constexpr size_t kMaxHostingHistory = 1024;  // the most receipts of a vault one call reads
struct HostingPinParams {
  Json receipts, membership;  // the vault's receipts, oldest first (they may start before the ones this device saw), and the chain they were made under
  Bytes pinned;               // the Hub key this device trusts now
  std::optional<HostingPosition> position;  // the last receipt it followed; none before the first
  Json known_membership = Json::MakeArray();
  int64_t minimum_head = 0;   // how far this device has read the journal
};
struct HostingPin {
  bool moved = false;      // false: the vault is where this device looks already, or the receipts add nothing
  bool to_cloud = false;   // the last move went to the hosted service, else to a computer
  HostingFollowed followed;
};
// Every receipt is verified link by link from the pinned key (from the stored position once there is one), so nothing but the Hub being left can say where the vault went.
HostingPin FollowHostingPin(const Crypto& crypto, const HostingPinParams& params);

// The offer's payload commits to this checkpoint. Returns the checkpoint's description.
Json VerifyHostingCheckpoint(const Crypto& crypto, const Json& offer, const Json& membership, const Json& snapshot);
// And to exactly these files. Returns the inventory.
Json VerifyHostingCopy(const Crypto& crypto, const Json& offer, const Json& membership, const Json& snapshot, const Json& files);

}  // namespace crescent::sync
