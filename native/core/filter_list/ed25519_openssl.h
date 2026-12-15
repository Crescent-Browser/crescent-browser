// Copyright 2026 Crescent Authors. MIT License.
// Ed25519 verification for the filter-list manifest, on OpenSSL 3 or BoringSSL (the same source builds against both; <openssl/base.h> says which):
// the tests use OpenSSL, and a desktop browser would link it against Chromium's BoringSSL (ED25519_verify, as the plan names). Not part of the
// verifier library: the host chooses its provider.
#pragma once

#include <array>
#include <cstdint>
#include <string_view>

namespace crescent::filter_list {

// An Ed25519Verify (manifest.h).
bool OpenSslEd25519Verify(std::string_view message, const std::array<uint8_t, 64>& signature, const std::array<uint8_t, 32>& public_key);

}  // namespace crescent::filter_list
