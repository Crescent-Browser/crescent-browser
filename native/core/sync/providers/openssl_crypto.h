// Copyright 2026 Crescent Authors. MIT License.
// A crescent_crypto table on OpenSSL 3 or BoringSSL (the same source builds against both; <openssl/base.h> says which). The tests, the fake phone and the dev Hub use
// OpenSSL; the desktop browser links it against Chromium's BoringSSL. iOS hosts write their own table on CryptoKit. Not part of the library sources: the host
// chooses its provider.
#pragma once

#include <cstdint>
#include <map>
#include <mutex>

#include "native/core/sync/crescent_sync.h"

namespace crescent::sync::providers {

class OpenSslCrypto {
 public:
  OpenSslCrypto();
  ~OpenSslCrypto();
  OpenSslCrypto(const OpenSslCrypto&) = delete;
  OpenSslCrypto& operator=(const OpenSslCrypto&) = delete;
  const crescent_crypto* table() const { return &table_; }

  struct Keys;  // key handles -> EC keys (public so the C callbacks in the .cc can name it)

 private:
  crescent_crypto table_;
  Keys* keys_;
};

}  // namespace crescent::sync::providers
