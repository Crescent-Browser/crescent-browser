// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/sync/bytes.h"

#include <cstddef>
#include <cstdint>
#include <string>

#include "native/core/sync/json.h"

namespace crescent::sync {
namespace {
const char kStd[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
const char kUrl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

std::string Encode(const Bytes& b, const char* alphabet, bool pad) {
  std::string out;
  size_t i = 0;
  for (; i + 2 < b.size(); i += 3) {
    const uint32_t v = (b[i] << 16) | (b[i + 1] << 8) | b[i + 2];
    out.push_back(alphabet[(v >> 18) & 63]); out.push_back(alphabet[(v >> 12) & 63]);
    out.push_back(alphabet[(v >> 6) & 63]); out.push_back(alphabet[v & 63]);
  }
  if (i + 1 == b.size()) {
    const uint32_t v = b[i] << 16;
    out.push_back(alphabet[(v >> 18) & 63]); out.push_back(alphabet[(v >> 12) & 63]);
    if (pad) out += "==";
  } else if (i + 2 == b.size()) {
    const uint32_t v = (b[i] << 16) | (b[i + 1] << 8);
    out.push_back(alphabet[(v >> 18) & 63]); out.push_back(alphabet[(v >> 12) & 63]); out.push_back(alphabet[(v >> 6) & 63]);
    if (pad) out += "=";
  }
  return out;
}
int Value(char c, const char* alphabet) {
  for (int i = 0; i < 64; ++i) if (alphabet[i] == c) return i;
  return -1;
}
Bytes Decode(const std::string& text, const char* alphabet, bool pad) {
  std::string body = text;
  if (pad) {
    if (text.size() % 4 != 0) throw ProtocolError("BAD_ENCODING", "base64 length");
    size_t padding = 0;
    while (!body.empty() && body.back() == '=') { body.pop_back(); ++padding; }
    if (padding > 2) throw ProtocolError("BAD_ENCODING", "base64 padding");
  }
  Bytes out;
  uint32_t acc = 0;
  int bits = 0;
  for (char c : body) {
    const int v = Value(c, alphabet);
    if (v < 0) throw ProtocolError("BAD_ENCODING", "base64 character");
    acc = (acc << 6) | static_cast<uint32_t>(v);
    bits += 6;
    if (bits >= 8) { out.push_back(static_cast<uint8_t>((acc >> (bits - 8)) & 0xFF)); bits -= 8; }
  }
  if (Encode(out, alphabet, pad) != text) throw ProtocolError("BAD_ENCODING", "noncanonical base64");
  return out;
}
}  // namespace

std::string Base64(const Bytes& bytes) { return Encode(bytes, kStd, true); }
Bytes DecodeBase64(const std::string& text, size_t min, size_t max) {
  Bytes out = Decode(text, kStd, true);
  if (out.size() < min || out.size() > max) throw ProtocolError("BAD_ENCODING", "base64 byte length");
  return out;
}
std::string Base64Url(const Bytes& bytes) { return Encode(bytes, kUrl, false); }
Bytes DecodeBase64Url(const std::string& text) { return Decode(text, kUrl, false); }
std::string Hex(const Bytes& bytes) {
  static const char kHex[] = "0123456789abcdef";
  std::string out;
  for (uint8_t b : bytes) { out.push_back(kHex[b >> 4]); out.push_back(kHex[b & 15]); }
  return out;
}
Bytes DecodeHex(const std::string& text) {
  if (text.size() % 2) throw ProtocolError("BAD_ENCODING", "hex length");
  Bytes out;
  auto nib = [](char c) -> int { if (c >= '0' && c <= '9') return c - '0'; if (c >= 'a' && c <= 'f') return c - 'a' + 10; return -1; };
  for (size_t i = 0; i < text.size(); i += 2) {
    const int a = nib(text[i]), b = nib(text[i + 1]);
    if (a < 0 || b < 0) throw ProtocolError("BAD_ENCODING", "hex character");
    out.push_back(static_cast<uint8_t>(a * 16 + b));
  }
  return out;
}

}  // namespace crescent::sync
