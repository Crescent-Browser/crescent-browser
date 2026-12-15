// Copyright 2026 Crescent Authors. MIT License.
// Pairing (SPEC 9): the QR code, the pair key and MACs, the check number, and the phone's verification of an approval.
// packages/protocol/src/pairing.mjs is the reference.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "native/core/sync/bytes.h"
#include "native/core/sync/crypto.h"
#include "native/core/sync/json.h"
#include "native/core/sync/membership.h"

namespace crescent::sync {

constexpr int64_t kPairTtlMs = 10 * 60 * 1000;
constexpr int kPairMaxAttempts = 5;

Bytes PairKey(const Crypto& crypto, const Bytes& secret, const std::string& vault);
// payload: {v:2, vault, hub:<b64 65-byte key>, s:<b64 16-byte secret>, exp:<ms>, routes:[{k:"bonjour"}|{k:"ip",host,port}]}
std::string QrText(const Json& payload);
// Validates the whole payload (SPEC 9.1). Throws ProtocolError("BAD_QR", why).
Json ParseQr(const Crypto& crypto, const std::string& text);
std::string RequestMac(const Crypto& crypto, const Bytes& key, const Json& request_without_mac);
std::string ResponseMac(const Crypto& crypto, const Bytes& key, const Json& response_without_mac);
std::string CheckNumber(const Crypto& crypto, const Bytes& secret, const Bytes& hub_public, const Bytes& device_public);
bool SameMac(const std::string& a, const std::string& b);

struct Approved { Bytes vault_key; int64_t epoch = 0; Chain chain; std::vector<Json> membership; };
// The phone's checks of an approval (SPEC 9.3). Throws ProtocolError("BAD_APPROVAL", reason) with the reasons of the reference.
Approved VerifyApproval(const Crypto& crypto, const Json& response, const Bytes& secret, const std::string& vault, const Bytes& hub_public, const KeyPair& own);

}  // namespace crescent::sync
