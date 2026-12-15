// Copyright 2026 Crescent Authors. MIT License.
// Recovery Kit and backup bundle (SPEC 11). packages/protocol/src/kit.mjs is the reference.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "native/core/sync/bytes.h"
#include "native/core/sync/crypto.h"
#include "native/core/sync/json.h"
#include "native/core/sync/membership.h"

namespace crescent::sync {

std::string Base32(const Bytes& bytes);           // Crockford, no padding
Bytes Unbase32(const std::string& text);          // ignores case, spaces, dashes; O,I,L read as 0,1,1. Throws BAD_KIT.

struct Kit { Bytes vault_bytes, recovery_private; };
std::string KitCode(const Crypto& crypto, const Kit& kit);       // "CRKIT2-" + groups of four (the checksum is SHA-256)
Kit ParseKitCode(const Crypto& crypto, const std::string& code); // throws BAD_KIT
Json KitFile(const std::string& vault, const Bytes& recovery_private);

constexpr const char* kBackupType = "vault-backup";
// The bundle for `snapshot`: the chain cut at snapshot.membershipIndex. Throws BAD_REQUEST when the chain is shorter.
Json ExportBackup(const Crypto& crypto, const std::vector<Json>& membership, const Json& snapshot);

struct Restored {
  Bytes vault_key;
  int64_t epoch = 0;
  Chain chain;
  Json state;
  Json snapshot;
  KeyPair recovery_key;
};
// Throws ProtocolError (BAD_REQUEST, UNAUTHORIZED, BAD_SIGNATURE, BAD_MEMBERSHIP, BAD_CIPHERTEXT). The caller releases recovery_key.
// A snapshot above `reader_version` is refused (UPDATE_REQUIRED) before anything is opened.
Restored RestoreFromBackup(const Crypto& crypto, const Kit& kit, const Json& backup, int64_t reader_version = 2);

}  // namespace crescent::sync
