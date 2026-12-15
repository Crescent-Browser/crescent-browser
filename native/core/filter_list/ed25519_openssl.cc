// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/filter_list/ed25519_openssl.h"

#include <openssl/evp.h>
#if defined(OPENSSL_IS_BORINGSSL)
#include <openssl/curve25519.h>
#endif

namespace crescent::filter_list {

bool OpenSslEd25519Verify(std::string_view message, const std::array<uint8_t, 64>& signature, const std::array<uint8_t, 32>& public_key) {
  const auto* data = reinterpret_cast<const uint8_t*>(message.data());
#if defined(OPENSSL_IS_BORINGSSL)
  return ED25519_verify(data, message.size(), signature.data(), public_key.data()) == 1;
#else
  EVP_PKEY* key = EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, nullptr, public_key.data(), public_key.size());
  EVP_MD_CTX* context = EVP_MD_CTX_new();
  const bool verified = key && context && EVP_DigestVerifyInit(context, nullptr, nullptr, nullptr, key) == 1 &&
                        EVP_DigestVerify(context, signature.data(), signature.size(), data, message.size()) == 1;
  EVP_MD_CTX_free(context);
  EVP_PKEY_free(key);
  return verified;
#endif
}

}  // namespace crescent::filter_list
