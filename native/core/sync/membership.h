// Copyright 2026 Crescent Authors. MIT License.
// Membership records and the chain they form (SPEC 4). packages/protocol/src/membership.mjs is the reference.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "native/core/sync/bytes.h"
#include "native/core/sync/crypto.h"
#include "native/core/sync/json.h"

namespace crescent::sync {

constexpr size_t kWrapBytes = 65 + 32 + 16;
constexpr size_t kMaxActiveMembers = 64;
// An ordinary member may add a device only while fewer than this many are active, so the Recovery Kit always has room to enrol replacements.
constexpr size_t kOrdinaryAddLimit = 24;
// The Recovery Kit may enrol replacements up to this many active devices (a revocation wraps for everyone who remains, so it needs room for one fewer).
constexpr size_t kRecoveryAddLimit = kMaxActiveMembers - 1;
extern const char kZeroHash[];  // 64 zeros

struct Member { Bytes public_key; std::string role; bool active = true; };
struct Chain {
  std::string vault;
  int64_t epoch = 0, index = 0;
  std::string head;  // hex hash of the last record
  std::map<std::string, Member> members;
};

std::string DeviceIdOf(const Crypto& crypto, const Bytes& public_key);
// The vault id derived from the founder key and the nonce of the founding record (SPEC 2.3).
std::string VaultIdOf(const Crypto& crypto, const Bytes& founder_public_key, const Bytes& nonce);
Bytes RecordSigningBytes(const Json& record);
std::string RecordHash(const Crypto& crypto, const Json& record);
Bytes WrapInfo(const std::string& vault, int64_t epoch, const std::string& device);
std::string WrapVaultKey(const Crypto& crypto, const std::string& vault, int64_t epoch, const std::string& device, const Bytes& public_key,
                         const Bytes& vault_key, const KeyPair* ephemeral = nullptr);
// Throws BAD_CIPHERTEXT / BAD_ENCODING.
Bytes UnwrapVaultKey(const Crypto& crypto, const std::string& vault, int64_t epoch, const std::string& device, const KeyPair& key, const std::string& wrap);

// Record makers. `signer` is the signing key (handle + public key).
Json SignRecord(const Crypto& crypto, Json record_without_signature, const KeyPair& signer);
// The vault id comes from the key and nonce (empty nonce = 16 random bytes); read it back from the record's `vault`.
Json CreateRecord(const Crypto& crypto, const KeyPair& key, const Bytes& nonce = Bytes());
struct AddParams {
  std::string vault; Json prev; int64_t index = 0, epoch = 0;
  KeyPair signer; Bytes public_key; std::string role = "member"; Bytes vault_key; const KeyPair* ephemeral = nullptr;
};
Json AddRecord(const Crypto& crypto, const AddParams& p);
struct RevokeTarget { std::string device; Bytes public_key; };
Json RevokeRecord(const Crypto& crypto, const std::string& vault, const Json& prev, int64_t index, int64_t new_epoch, const KeyPair& signer,
                  const std::string& device, const std::vector<RevokeTarget>& remaining, const Bytes& new_vault_key);

// Shape only: throws BAD_MEMBERSHIP.
void CheckRecordShape(const Crypto& crypto, const Json& record);
// Applies one record to a chain (null before the first). Throws ProtocolError(BAD_MEMBERSHIP | RECOVERY_REQUIRED | BAD_SIGNATURE | UNAUTHORIZED | DEVICE_REVOKED).
Chain ApplyRecord(const Crypto& crypto, const Chain* state, const Json& record);
Chain VerifyChain(const Crypto& crypto, const std::vector<Json>& records);
// The wrap of the vault key of `epoch` addressed to `device`, from the chain's records, or nullopt.
std::optional<std::string> WrapFor(const std::vector<Json>& records, const std::string& device, int64_t epoch);

}  // namespace crescent::sync
