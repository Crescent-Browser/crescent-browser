// Copyright 2026 Crescent Authors. MIT License.
// The core's view of the host's crypto (the C table in crescent_sync.h), and what is built on it: HKDF (RFC 5869) and
// HPKE base mode (RFC 9180, DHKEM(P-256, HKDF-SHA256), HKDF-SHA256, AES-128-GCM), as SPEC 4.3 needs.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

#include "native/core/sync/bytes.h"
#include "native/core/sync/crescent_sync.h"

namespace crescent::sync {

struct KeyPair {
  uint64_t handle = 0;  // opaque to the core; 0 means "none"
  Bytes public_key;     // 65 bytes, SEC1 uncompressed
};

// Wraps a crescent_crypto table. Failures throw ProtocolError("CRYPTO"). The table must outlive the object.
class Crypto {
 public:
  explicit Crypto(const crescent_crypto* table);
  Bytes Random(size_t n) const;
  Bytes Sha256(const Bytes& data) const;
  Bytes HmacSha256(const Bytes& key, const Bytes& data) const;
  Bytes Hkdf(const Bytes& ikm, const Bytes& salt, const Bytes& info, size_t length) const;
  // HKDF-Expand alone (RFC 5869 2.3): `prk` is already a pseudorandom key. HPKE's LabeledExpand is this, never extract-then-expand.
  Bytes HkdfExpand(const Bytes& prk, const Bytes& info, size_t length) const;
  Bytes AeadSeal(const Bytes& key, const Bytes& nonce, const Bytes& aad, const Bytes& plaintext) const;
  // Throws ProtocolError("BAD_CIPHERTEXT") when authentication fails.
  Bytes AeadOpen(const Bytes& key, const Bytes& nonce, const Bytes& aad, const Bytes& sealed) const;
  KeyPair Generate() const;
  KeyPair ImportScalar(const Bytes& scalar32) const;
  Bytes Sign(uint64_t handle, const Bytes& message) const;
  bool Verify(const Bytes& public_key, const Bytes& message, const Bytes& signature) const;
  // A SEC1 uncompressed point (first byte 0x04) on the curve.
  bool ValidPublicKey(const Bytes& public_key) const;
  Bytes Ecdh(uint64_t handle, const Bytes& peer_public) const;
  void Release(uint64_t handle) const;

  // HPKE base mode. `ephemeral` (optional) fixes the sender key for reproducible vectors.
  Bytes HpkeSeal(const Bytes& recipient_public, const Bytes& info, const Bytes& aad, const Bytes& plaintext,
                 const KeyPair* ephemeral = nullptr) const;
  Bytes HpkeOpen(uint64_t recipient_handle, const Bytes& recipient_public, const Bytes& info, const Bytes& aad, const Bytes& blob) const;

 private:
  const crescent_crypto* t_;
};

}  // namespace crescent::sync
