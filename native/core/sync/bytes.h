// Copyright 2026 Crescent Authors. MIT License.
// Byte strings and the encodings of SPEC 2.2: canonical base64, base64url (no padding) and lower-case hex.
#pragma once

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <vector>

namespace crescent::sync {

using Bytes = std::vector<uint8_t>;

inline Bytes ToBytes(const std::string& s) { return Bytes(s.begin(), s.end()); }
inline std::string ToString(const Bytes& b) { return std::string(b.begin(), b.end()); }
inline Bytes Concat(std::initializer_list<const Bytes*> parts) {
  Bytes out;
  for (const Bytes* p : parts) out.insert(out.end(), p->begin(), p->end());
  return out;
}
inline void Append(Bytes* out, const Bytes& more) { out->insert(out->end(), more.begin(), more.end()); }
inline void Append(Bytes* out, const std::string& more) { out->insert(out->end(), more.begin(), more.end()); }

std::string Base64(const Bytes& bytes);
// Throws ProtocolError("BAD_ENCODING") unless `text` is canonical padded base64 (re-encoding gives `text`) with a byte length in [min, max].
Bytes DecodeBase64(const std::string& text, size_t min = 0, size_t max = SIZE_MAX);
std::string Base64Url(const Bytes& bytes);
Bytes DecodeBase64Url(const std::string& text);
std::string Hex(const Bytes& bytes);
Bytes DecodeHex(const std::string& text);

}  // namespace crescent::sync
