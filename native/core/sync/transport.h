// Copyright 2026 Crescent Authors. MIT License.
// Transport v2 (SPEC 10): what is signed in a request and a response, version negotiation, Bonjour, the error table.
#pragma once

#include <cstdint>
#include <string>

#include "native/core/sync/bytes.h"
#include "native/core/sync/crypto.h"
#include "native/core/sync/json.h"

namespace crescent::sync {

constexpr const char* kServiceType = "_crescent-hub._tcp";
constexpr int64_t kProtocolMin = 2, kProtocolMax = 2;
constexpr int64_t kClockSkewMs = 5 * 60 * 1000;
// GET /v2/locate (SPEC 10.7): the answer is signed as a response whose "request signature" is this prefix followed by the asker's nonce, so it can never pass for the answer to a signed request.
inline constexpr char kLocateContext[] = "crescent/v2/locate:";

struct ErrorInfo { int status; bool retry; };
// nullptr for a code the table does not know.
const ErrorInfo* LookupError(const std::string& code);
Json ErrorTable();  // {CODE:{status,retry}} as in transport.json

struct RequestParts {
  std::string method, path;  // path includes the query string
  Bytes body;
  int64_t timestamp = 0;
  std::string nonce, device;
};
Bytes RequestSigningBytes(const Crypto& crypto, const RequestParts& parts);
std::string SignRequest(const Crypto& crypto, uint64_t key_handle, const RequestParts& parts);
bool VerifyRequest(const Crypto& crypto, const Bytes& public_key, const RequestParts& parts, const std::string& signature);

struct ResponseParts { std::string request_signature; int status = 0; Bytes body; };
Bytes ResponseSigningBytes(const Crypto& crypto, const ResponseParts& parts);
std::string SignResponse(const Crypto& crypto, uint64_t key_handle, const ResponseParts& parts);
bool VerifyResponse(const Crypto& crypto, const Bytes& hub_public_key, const ResponseParts& parts, const std::string& signature);

// SPEC 10.7: whether an answer to `GET /v2/locate?nonce=N` proves that `endpoint` ("ipv4:port", the address the question was sent to) is one the Hub itself listens on. "" when it does; otherwise
// NOT_THIS_HUB (not signed by `hub_public_key`, another nonce, another key inside, a time more than kClockSkewMs from `now_ms`, not well formed) or NOT_THIS_ADDRESS (a good answer of the Hub
// that does not list `endpoint`: something forwards to it).
std::string CheckLocateAnswer(const Crypto& crypto, const Bytes& hub_public_key, const std::string& nonce, int status, const std::string& signature, const std::string& body, int64_t now_ms,
                              const std::string& endpoint);

// {"ok":true,"version":n} or {"ok":false,"error":"VERSION_UNSUPPORTED","client":{min,max},"hub":{min,max},"hint":"update-app"|"update-hub"}.
Json Negotiate(int64_t client_min, int64_t client_max, int64_t hub_min, int64_t hub_max);

std::string BonjourHint(const Crypto& crypto, const std::string& vault);
Json BonjourTxt(const Crypto& crypto, const std::string& vault, const std::string& hub_device);

}  // namespace crescent::sync
