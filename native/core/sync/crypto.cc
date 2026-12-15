// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/sync/crypto.h"

#include <cstddef>
#include <cstdint>
#include <string>

#include "native/core/sync/json.h"

namespace crescent::sync {
namespace {
void Ok(int rc, const char* what) { if (rc != 0) throw ProtocolError("CRYPTO", what); }
Bytes I2osp(uint32_t n, size_t len) { Bytes b(len); for (size_t i = 0; i < len; ++i) b[len - 1 - i] = static_cast<uint8_t>(n >> (8 * i)); return b; }
const uint8_t* P(const Bytes& b) { return b.empty() ? nullptr : b.data(); }

const Bytes& KemSuite() { static const Bytes s = [] { Bytes b = ToBytes("KEM"); Append(&b, I2osp(0x0010, 2)); return b; }(); return s; }
const Bytes& HpkeSuite() { static const Bytes s = [] { Bytes b = ToBytes("HPKE"); Append(&b, I2osp(0x0010, 2)); Append(&b, I2osp(0x0001, 2)); Append(&b, I2osp(0x0001, 2)); return b; }(); return s; }
}  // namespace

Crypto::Crypto(const crescent_crypto* table) : t_(table) {
  if (!t_ || t_->struct_size < sizeof(crescent_crypto)) throw ProtocolError("CRYPTO", "the crypto table is shorter than this core expects (older host?)");
  if (!t_->random_bytes || !t_->sha256 || !t_->hmac_sha256 || !t_->aead_seal || !t_->aead_open || !t_->p256_generate ||
      !t_->p256_import_scalar || !t_->p256_sign || !t_->p256_ecdh || !t_->p256_verify || !t_->p256_release || !t_->p256_validate_public)
    throw ProtocolError("CRYPTO", "crypto table is incomplete");
}
Bytes Crypto::Random(size_t n) const { Bytes b(n); if (n) Ok(t_->random_bytes(t_->user, b.data(), n), "random"); return b; }
Bytes Crypto::Sha256(const Bytes& data) const { Bytes out(32); Ok(t_->sha256(t_->user, P(data), data.size(), out.data()), "sha256"); return out; }
Bytes Crypto::HmacSha256(const Bytes& key, const Bytes& data) const {
  Bytes out(32);
  Ok(t_->hmac_sha256(t_->user, P(key), key.size(), P(data), data.size(), out.data()), "hmac");
  return out;
}
Bytes Crypto::Hkdf(const Bytes& ikm, const Bytes& salt, const Bytes& info, size_t length) const {
  return HkdfExpand(HmacSha256(salt.empty() ? Bytes(32, 0) : salt, ikm), info, length);
}
Bytes Crypto::HkdfExpand(const Bytes& prk, const Bytes& info, size_t length) const {
  Bytes okm, block;
  for (uint8_t counter = 1; okm.size() < length; ++counter) {
    Bytes input = block;
    Append(&input, info);
    input.push_back(counter);
    block = HmacSha256(prk, input);
    Append(&okm, block);
  }
  okm.resize(length);
  return okm;
}
Bytes Crypto::AeadSeal(const Bytes& key, const Bytes& nonce, const Bytes& aad, const Bytes& plaintext) const {
  if (nonce.size() != 12 || (key.size() != 16 && key.size() != 32)) throw ProtocolError("CRYPTO", "aead parameters");
  Bytes out(plaintext.size() + 16);
  Ok(t_->aead_seal(t_->user, key.data(), key.size(), nonce.data(), P(aad), aad.size(), P(plaintext), plaintext.size(), out.data()), "aead seal");
  return out;
}
Bytes Crypto::AeadOpen(const Bytes& key, const Bytes& nonce, const Bytes& aad, const Bytes& sealed) const {
  if (nonce.size() != 12 || (key.size() != 16 && key.size() != 32) || sealed.size() < 16) throw ProtocolError("BAD_CIPHERTEXT", "aead parameters");
  Bytes out(sealed.size() - 16);
  if (t_->aead_open(t_->user, key.data(), key.size(), nonce.data(), P(aad), aad.size(), sealed.data(), sealed.size(), out.data()) != 0)
    throw ProtocolError("BAD_CIPHERTEXT", "authentication failed");
  return out;
}
KeyPair Crypto::Generate() const {
  KeyPair k; k.public_key.resize(65);
  Ok(t_->p256_generate(t_->user, &k.handle, k.public_key.data()), "p256 generate");
  return k;
}
KeyPair Crypto::ImportScalar(const Bytes& scalar) const {
  if (scalar.size() != 32) throw ProtocolError("CRYPTO", "scalar length");
  KeyPair k; k.public_key.resize(65);
  Ok(t_->p256_import_scalar(t_->user, scalar.data(), &k.handle, k.public_key.data()), "p256 import");
  return k;
}
Bytes Crypto::Sign(uint64_t handle, const Bytes& message) const {
  Bytes sig(64);
  Ok(t_->p256_sign(t_->user, handle, P(message), message.size(), sig.data()), "p256 sign");
  return sig;
}
bool Crypto::Verify(const Bytes& pub, const Bytes& message, const Bytes& sig) const {
  if (pub.size() != 65 || pub[0] != 4 || sig.size() != 64) return false;
  return t_->p256_verify(t_->user, pub.data(), P(message), message.size(), sig.data()) == 0;
}
bool Crypto::ValidPublicKey(const Bytes& pub) const {
  return pub.size() == 65 && pub[0] == 4 && t_->p256_validate_public(t_->user, pub.data()) == 0;
}
Bytes Crypto::Ecdh(uint64_t handle, const Bytes& peer) const {
  if (peer.size() != 65) throw ProtocolError("CRYPTO", "peer key length");
  Bytes out(32);
  Ok(t_->p256_ecdh(t_->user, handle, peer.data(), out.data()), "p256 ecdh");
  return out;
}
void Crypto::Release(uint64_t handle) const { if (handle) t_->p256_release(t_->user, handle); }

// ---- HPKE ----------------------------------------------------------------------------------------
namespace {
Bytes LabeledExtract(const Crypto& c, const Bytes& suite, const Bytes& salt, const std::string& label, const Bytes& ikm) {
  Bytes labeled = ToBytes("HPKE-v1");
  Append(&labeled, suite); Append(&labeled, label); Append(&labeled, ikm);
  return c.HmacSha256(salt.empty() ? Bytes(32, 0) : salt, labeled);
}
Bytes LabeledExpand(const Crypto& c, const Bytes& suite, const Bytes& prk, const std::string& label, const Bytes& info, size_t length) {
  Bytes labeled = I2osp(static_cast<uint32_t>(length), 2);
  Append(&labeled, std::string("HPKE-v1")); Append(&labeled, suite); Append(&labeled, label); Append(&labeled, info);
  return c.HkdfExpand(prk, labeled, length);
}
struct Schedule { Bytes key, base_nonce; };
Schedule KeySchedule(const Crypto& c, const Bytes& shared, const Bytes& info) {
  const Bytes psk_id_hash = LabeledExtract(c, HpkeSuite(), Bytes(), "psk_id_hash", Bytes());
  const Bytes info_hash = LabeledExtract(c, HpkeSuite(), Bytes(), "info_hash", info);
  Bytes context{0};
  Append(&context, psk_id_hash); Append(&context, info_hash);
  const Bytes secret = LabeledExtract(c, HpkeSuite(), shared, "secret", Bytes());
  return {LabeledExpand(c, HpkeSuite(), secret, "key", context, 16), LabeledExpand(c, HpkeSuite(), secret, "base_nonce", context, 12)};
}
Bytes ExtractAndExpand(const Crypto& c, const Bytes& dh, const Bytes& kem_context) {
  const Bytes eae = LabeledExtract(c, KemSuite(), Bytes(), "eae_prk", dh);
  return LabeledExpand(c, KemSuite(), eae, "shared_secret", kem_context, 32);
}
}  // namespace

Bytes Crypto::HpkeSeal(const Bytes& recipient_public, const Bytes& info, const Bytes& aad, const Bytes& plaintext, const KeyPair* ephemeral) const {
  KeyPair fresh;
  const KeyPair* e = ephemeral;
  if (!e) { fresh = Generate(); e = &fresh; }
  Bytes dh;
  try { dh = Ecdh(e->handle, recipient_public); } catch (...) { if (!ephemeral) Release(fresh.handle); throw; }
  if (!ephemeral) Release(fresh.handle);
  Bytes kem_context = e->public_key;
  Append(&kem_context, recipient_public);
  const Bytes shared = ExtractAndExpand(*this, dh, kem_context);
  const Schedule s = KeySchedule(*this, shared, info);
  Bytes out = e->public_key;
  Append(&out, AeadSeal(s.key, s.base_nonce, aad, plaintext));
  return out;
}
Bytes Crypto::HpkeOpen(uint64_t handle, const Bytes& recipient_public, const Bytes& info, const Bytes& aad, const Bytes& blob) const {
  if (blob.size() < 65 + 16) throw ProtocolError("BAD_CIPHERTEXT", "wrap too short");
  const Bytes enc(blob.begin(), blob.begin() + 65);
  Bytes dh;
  try { dh = Ecdh(handle, enc); } catch (const ProtocolError&) { throw ProtocolError("BAD_CIPHERTEXT", "bad ephemeral key"); }
  Bytes kem_context = enc;
  Append(&kem_context, recipient_public);
  const Bytes shared = ExtractAndExpand(*this, dh, kem_context);
  const Schedule s = KeySchedule(*this, shared, info);
  return AeadOpen(s.key, s.base_nonce, aad, Bytes(blob.begin() + 65, blob.end()));
}

}  // namespace crescent::sync
