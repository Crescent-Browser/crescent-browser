// Copyright 2026 Crescent Authors. MIT License.
// Envelopes and snapshots (SPEC 3): sealing, structure checks, signatures, opening. packages/protocol/src/envelope.mjs is the reference.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

#include "native/core/sync/bytes.h"
#include "native/core/sync/crypto.h"
#include "native/core/sync/json.h"

namespace crescent::sync {

constexpr int64_t kProtocolVersion = 2;
constexpr size_t kMaxEnvelopeBytes = 256 * 1024;
constexpr size_t kMaxCommandBytes = 128 * 1024;
constexpr size_t kMaxCiphertextBytes = kMaxCommandBytes + 16;
constexpr size_t kMaxSnapshotBytes = 24 * 1024 * 1024;  // the state budget is 16 MiB (SPEC 6.8)
constexpr size_t kMaxSnapshotDevices = 64;  // active members only (SPEC 3.5)

bool Id22Ok(const std::string& s);
bool CommandIdOk(const std::string& s);

struct VaultKeys { Bytes op, snapshot; };
VaultKeys DeriveKeys(const Crypto& crypto, const Bytes& vault_key, const std::string& vault);

Bytes AadBytes(const Json& envelope);
Bytes SigningBytes(const Json& envelope);
// Structure as received (what a Hub checks before it looks at keys). Throws BAD_ENVELOPE, TOO_LARGE or VERSION_UNSUPPORTED.
void CheckEnvelope(const Json& envelope);

struct SealParams {
  Bytes vault_key;
  std::string vault, device;
  KeyPair key;  // the device key (handle + public key)
  int64_t device_seq = 0, key_epoch = 0, base_seq = 0, min_reader_version = 2;
  Json command;
  Bytes nonce;  // 12 bytes; empty = fresh random
  bool unchecked = false;  // seal a command that is not valid: only for tests of what a receiver does with one
};
Json SealCommand(const Crypto& crypto, const SealParams& params);
bool VerifyEnvelope(const Crypto& crypto, const Json& envelope, const Bytes& device_public);
// Throws UPDATE_REQUIRED (needs a newer reader; the plaintext is not opened), BAD_CIPHERTEXT (authentication failed), INVALID_COMMAND (authenticated
// but not a valid command: the replica consumes the seq, SPEC 7.2).
Json OpenCommand(const Crypto& crypto, const Bytes& vault_key, const Json& envelope, int64_t reader_version = kProtocolVersion);

// ---- a snapshot's file (SPEC 6.9) ----
// nonce (12) ‖ AES-256-GCM(key, nonce, aad = "crescent/v2/blob" 0x00 ‖ vault, file), the tag at the end. The Hub keeps it by the SHA-256 of those bytes;
// the key travels only inside the capture.
Bytes FileAad(const std::string& vault);
struct SealedFile {
  Bytes sealed;      // for PUT /v2/blob/<hash>
  std::string hash;  // the capture's hash, bytes and key (base64)
  int64_t bytes = 0;
  std::string key;
};
// `key` (32 bytes) and `nonce` (12) are drawn at random when empty; fixed ones are for vectors only. Throws BAD_REQUEST, TOO_LARGE (over 12 MiB sealed).
SealedFile SealFile(const Crypto& crypto, const std::string& vault, const Bytes& file, const Bytes& key = {}, const Bytes& nonce = {});
// The file a capture names. Throws BAD_REQUEST (not a capture, or not a vault id), BLOB_MISMATCH (the bytes are not the capture's length and hash; checked
// before anything is decrypted) or BAD_CIPHERTEXT (they do not open with its key in this vault).
Bytes OpenFile(const Crypto& crypto, const std::string& vault, const Json& capture, const Bytes& sealed);

// ---- snapshots ----
// Structure as received. Throws BAD_SNAPSHOT or VERSION_UNSUPPORTED.
void CheckSnapshot(const Json& snapshot);
Bytes SnapshotAad(const Json& snapshot);
Bytes SnapshotSigningBytes(const Json& snapshot);
struct SnapshotParams {
  Bytes vault_key;
  std::string vault, device;
  KeyPair key;
  int64_t up_to = 0, key_epoch = 0, membership_index = 0, min_reader_version = 2;
  Json device_seqs;  // object: device -> last deviceSeq
  Json state;        // serialized reducer state (SPEC 6.7)
  Bytes nonce;
  bool unchecked = false;  // seal min_reader_version as given even if the state needs more: only for tests of what a reader refuses
};
// The state's own reader version (captures need 3) raises min_reader_version.
Json SealSnapshot(const Crypto& crypto, const SnapshotParams& params);
// Throws BAD_CIPHERTEXT when authentication fails, BAD_SNAPSHOT when the state needs a newer reader than the snapshot says.
Json OpenSnapshot(const Crypto& crypto, const Bytes& vault_key, const Json& snapshot);
bool VerifySnapshot(const Crypto& crypto, const Json& snapshot, const Bytes& device_public);

}  // namespace crescent::sync
