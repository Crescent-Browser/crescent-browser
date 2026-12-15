// Copyright 2026 Crescent Authors. MIT License.
// OpenSSL 3 deprecates the EC_KEY family; the table is small and stable, so the deprecated calls are used on purpose.
#define OPENSSL_SUPPRESS_DEPRECATED
#include "native/core/sync/providers/openssl_crypto.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <openssl/bn.h>
#include <openssl/ec.h>
#include <openssl/ecdh.h>
#include <openssl/ecdsa.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>


namespace crescent::sync::providers {

struct OpenSslCrypto::Keys {
  std::mutex mu;
  uint64_t next = 1;
  std::map<uint64_t, EC_KEY*> keys;
};

namespace {
struct EcKeyFree { void operator()(EC_KEY* k) const { EC_KEY_free(k); } };
using EcKey = std::unique_ptr<EC_KEY, EcKeyFree>;
struct PointFree { void operator()(EC_POINT* p) const { EC_POINT_free(p); } };
struct BnFree { void operator()(BIGNUM* b) const { BN_free(b); } };
struct CtxFree { void operator()(EVP_MD_CTX* c) const { EVP_MD_CTX_free(c); } };
struct SigFree { void operator()(ECDSA_SIG* s) const { ECDSA_SIG_free(s); } };

OpenSslCrypto::Keys* K(void* user) { return static_cast<OpenSslCrypto::Keys*>(user); }

EC_KEY* PublicKey(const uint8_t pub[65]) {
  EcKey key(EC_KEY_new_by_curve_name(NID_X9_62_prime256v1));
  if (!key || pub[0] != 4) return nullptr;
  const EC_GROUP* group = EC_KEY_get0_group(key.get());
  std::unique_ptr<EC_POINT, PointFree> point(EC_POINT_new(group));
  if (EC_POINT_oct2point(group, point.get(), pub, 65, nullptr) != 1) return nullptr;  // also checks the point is on the curve
  if (EC_KEY_set_public_key(key.get(), point.get()) != 1) return nullptr;
  return key.release();
}
void PublicBytes(const EC_KEY* key, uint8_t out[65]) {
  EC_POINT_point2oct(EC_KEY_get0_group(key), EC_KEY_get0_public_key(key), POINT_CONVERSION_UNCOMPRESSED, out, 65, nullptr);
}
uint64_t Store(OpenSslCrypto::Keys* ks, EC_KEY* key) {
  std::lock_guard<std::mutex> lock(ks->mu);
  const uint64_t handle = ks->next++;
  ks->keys[handle] = key;
  return handle;
}
EC_KEY* Find(OpenSslCrypto::Keys* ks, uint64_t handle) {
  std::lock_guard<std::mutex> lock(ks->mu);
  auto it = ks->keys.find(handle);
  return it == ks->keys.end() ? nullptr : it->second;
}

int RandomBytes(void*, uint8_t* out, size_t len) { return RAND_bytes(out, static_cast<int>(len)) == 1 ? 0 : 1; }
int Sha256(void*, const uint8_t* data, size_t len, uint8_t out[32]) { return EVP_Digest(data, len, out, nullptr, EVP_sha256(), nullptr) == 1 ? 0 : 1; }
int Hmac(void*, const uint8_t* key, size_t key_len, const uint8_t* data, size_t len, uint8_t out[32]) {
  unsigned int n = 32;
  static const uint8_t kEmpty[1] = {0};
  return HMAC(EVP_sha256(), key_len ? key : kEmpty, static_cast<int>(key_len), data ? data : kEmpty, len, out, &n) ? 0 : 1;
}
#if defined(OPENSSL_IS_BORINGSSL)
const EVP_AEAD* Aead(size_t key_len) { return key_len == 16 ? EVP_aead_aes_128_gcm() : key_len == 32 ? EVP_aead_aes_256_gcm() : nullptr; }
int AeadSeal(void*, const uint8_t* key, size_t key_len, const uint8_t nonce[12], const uint8_t* aad, size_t aad_len, const uint8_t* pt, size_t pt_len, uint8_t* out) {
  const EVP_AEAD* aead = Aead(key_len);
  if (!aead) return 1;
  EVP_AEAD_CTX ctx;
  if (!EVP_AEAD_CTX_init(&ctx, aead, key, key_len, 16, nullptr)) return 1;
  size_t out_len = 0;
  const int ok = EVP_AEAD_CTX_seal(&ctx, out, &out_len, pt_len + 16, nonce, 12, pt, pt_len, aad, aad_len);
  EVP_AEAD_CTX_cleanup(&ctx);
  return ok && out_len == pt_len + 16 ? 0 : 1;
}
int AeadOpen(void*, const uint8_t* key, size_t key_len, const uint8_t nonce[12], const uint8_t* aad, size_t aad_len, const uint8_t* ct, size_t ct_len, uint8_t* out) {
  const EVP_AEAD* aead = Aead(key_len);
  if (!aead || ct_len < 16) return 1;
  EVP_AEAD_CTX ctx;
  if (!EVP_AEAD_CTX_init(&ctx, aead, key, key_len, 16, nullptr)) return 1;
  size_t out_len = 0;
  const int ok = EVP_AEAD_CTX_open(&ctx, out, &out_len, ct_len - 16, nonce, 12, ct, ct_len, aad, aad_len);
  EVP_AEAD_CTX_cleanup(&ctx);
  return ok && out_len == ct_len - 16 ? 0 : 1;
}
#else
const EVP_CIPHER* Cipher(size_t key_len) { return key_len == 16 ? EVP_aes_128_gcm() : key_len == 32 ? EVP_aes_256_gcm() : nullptr; }
int AeadSeal(void*, const uint8_t* key, size_t key_len, const uint8_t nonce[12], const uint8_t* aad, size_t aad_len, const uint8_t* pt, size_t pt_len, uint8_t* out) {
  const EVP_CIPHER* cipher = Cipher(key_len);
  if (!cipher) return 1;
  std::unique_ptr<EVP_CIPHER_CTX, void (*)(EVP_CIPHER_CTX*)> ctx(EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free);
  int n = 0, total = 0;
  if (EVP_EncryptInit_ex(ctx.get(), cipher, nullptr, nullptr, nullptr) != 1 || EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_SET_IVLEN, 12, nullptr) != 1 ||
      EVP_EncryptInit_ex(ctx.get(), nullptr, nullptr, key, nonce) != 1) return 1;
  if (aad_len && EVP_EncryptUpdate(ctx.get(), nullptr, &n, aad, static_cast<int>(aad_len)) != 1) return 1;
  if (pt_len && EVP_EncryptUpdate(ctx.get(), out, &n, pt, static_cast<int>(pt_len)) != 1) return 1;
  total = n;
  if (EVP_EncryptFinal_ex(ctx.get(), out + total, &n) != 1) return 1;
  return EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_GET_TAG, 16, out + pt_len) == 1 ? 0 : 1;
}
int AeadOpen(void*, const uint8_t* key, size_t key_len, const uint8_t nonce[12], const uint8_t* aad, size_t aad_len, const uint8_t* ct, size_t ct_len, uint8_t* out) {
  const EVP_CIPHER* cipher = Cipher(key_len);
  if (!cipher || ct_len < 16) return 1;
  const size_t body = ct_len - 16;
  std::unique_ptr<EVP_CIPHER_CTX, void (*)(EVP_CIPHER_CTX*)> ctx(EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free);
  int n = 0;
  if (EVP_DecryptInit_ex(ctx.get(), cipher, nullptr, nullptr, nullptr) != 1 || EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_SET_IVLEN, 12, nullptr) != 1 ||
      EVP_DecryptInit_ex(ctx.get(), nullptr, nullptr, key, nonce) != 1) return 1;
  if (aad_len && EVP_DecryptUpdate(ctx.get(), nullptr, &n, aad, static_cast<int>(aad_len)) != 1) return 1;
  if (body && EVP_DecryptUpdate(ctx.get(), out, &n, ct, static_cast<int>(body)) != 1) return 1;
  uint8_t tag[16];
  std::copy(ct + body, ct + ct_len, tag);
  if (EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_SET_TAG, 16, tag) != 1) return 1;
  return EVP_DecryptFinal_ex(ctx.get(), out + body, &n) == 1 ? 0 : 1;
}
#endif
int Generate(void* user, uint64_t* handle, uint8_t pub[65]) {
  EcKey key(EC_KEY_new_by_curve_name(NID_X9_62_prime256v1));
  if (!key || EC_KEY_generate_key(key.get()) != 1) return 1;
  PublicBytes(key.get(), pub);
  *handle = Store(K(user), key.release());
  return 0;
}
int Import(void* user, const uint8_t scalar[32], uint64_t* handle, uint8_t pub[65]) {
  EcKey key(EC_KEY_new_by_curve_name(NID_X9_62_prime256v1));
  std::unique_ptr<BIGNUM, BnFree> d(BN_bin2bn(scalar, 32, nullptr));
  if (!key || !d || EC_KEY_set_private_key(key.get(), d.get()) != 1) return 1;
  const EC_GROUP* group = EC_KEY_get0_group(key.get());
  std::unique_ptr<EC_POINT, PointFree> point(EC_POINT_new(group));
  if (EC_POINT_mul(group, point.get(), d.get(), nullptr, nullptr, nullptr) != 1 || EC_KEY_set_public_key(key.get(), point.get()) != 1) return 1;
  PublicBytes(key.get(), pub);
  *handle = Store(K(user), key.release());
  return 0;
}
int Sign(void* user, uint64_t handle, const uint8_t* msg, size_t len, uint8_t sig[64]) {
  EC_KEY* key = Find(K(user), handle);
  if (!key) return 1;
  uint8_t digest[32];
  if (EVP_Digest(msg, len, digest, nullptr, EVP_sha256(), nullptr) != 1) return 1;
  std::unique_ptr<ECDSA_SIG, SigFree> s(ECDSA_do_sign(digest, 32, key));
  if (!s) return 1;
  const BIGNUM *r = nullptr, *sv = nullptr;
  ECDSA_SIG_get0(s.get(), &r, &sv);
  return (BN_bn2binpad(r, sig, 32) == 32 && BN_bn2binpad(sv, sig + 32, 32) == 32) ? 0 : 1;
}
int Ecdh(void* user, uint64_t handle, const uint8_t peer[65], uint8_t shared[32]) {
  EC_KEY* key = Find(K(user), handle);
  EcKey other(PublicKey(peer));
  if (!key || !other) return 1;
  return ECDH_compute_key(shared, 32, EC_KEY_get0_public_key(other.get()), key, nullptr) == 32 ? 0 : 1;
}
int Verify(void*, const uint8_t pub[65], const uint8_t* msg, size_t len, const uint8_t sig[64]) {
  EcKey key(PublicKey(pub));
  if (!key) return 1;
  uint8_t digest[32];
  if (EVP_Digest(msg, len, digest, nullptr, EVP_sha256(), nullptr) != 1) return 1;
  std::unique_ptr<ECDSA_SIG, SigFree> s(ECDSA_SIG_new());
  BIGNUM* r = BN_bin2bn(sig, 32, nullptr);
  BIGNUM* sv = BN_bin2bn(sig + 32, 32, nullptr);
  if (!s || !r || !sv || ECDSA_SIG_set0(s.get(), r, sv) != 1) return 1;
  return ECDSA_do_verify(digest, 32, s.get(), key.get()) == 1 ? 0 : 1;
}
void Release(void* user, uint64_t handle) {
  OpenSslCrypto::Keys* ks = K(user);
  std::lock_guard<std::mutex> lock(ks->mu);
  auto it = ks->keys.find(handle);
  if (it != ks->keys.end()) { EC_KEY_free(it->second); ks->keys.erase(it); }
}
int Validate(void*, const uint8_t pub[65]) {
  EcKey key(PublicKey(pub));
  return key ? 0 : 1;
}
}  // namespace

OpenSslCrypto::OpenSslCrypto() : keys_(new Keys) {
  table_ = {};
  table_.struct_size = sizeof(table_);
  table_.user = keys_;
  table_.random_bytes = RandomBytes;
  table_.sha256 = Sha256;
  table_.hmac_sha256 = Hmac;
  table_.aead_seal = AeadSeal;
  table_.aead_open = AeadOpen;
  table_.p256_generate = Generate;
  table_.p256_import_scalar = Import;
  table_.p256_sign = Sign;
  table_.p256_ecdh = Ecdh;
  table_.p256_verify = Verify;
  table_.p256_release = Release;
  table_.p256_validate_public = Validate;
}
OpenSslCrypto::~OpenSslCrypto() {
  for (auto& kv : keys_->keys) EC_KEY_free(kv.second);
  delete keys_;
}

}  // namespace crescent::sync::providers
