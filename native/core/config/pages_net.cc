// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/config/pages_net.h"

#include <algorithm>
#include <array>

namespace crescent::config {

namespace {

struct Range4 {
  uint32_t first;
  int bits;
};

constexpr uint32_t Address4(uint32_t a, uint32_t b, uint32_t c, uint32_t d) { return (a << 24) | (b << 16) | (c << 8) | d; }

constexpr std::array<Range4, 7> kLocal4 = {{
    {Address4(0, 0, 0, 0), 8},        // "this network"
    {Address4(10, 0, 0, 0), 8},       // private
    {Address4(100, 64, 0, 0), 10},    // shared, behind a carrier
    {Address4(127, 0, 0, 0), 8},      // loopback
    {Address4(169, 254, 0, 0), 16},   // link-local, and the metadata address of clouds
    {Address4(172, 16, 0, 0), 12},    // private
    {Address4(192, 168, 0, 0), 16},   // private
}};

constexpr std::array<Range4, 8> kSpecial4 = {{
    {Address4(192, 0, 0, 0), 24},      // protocol assignments
    {Address4(192, 0, 2, 0), 24},      // documentation
    {Address4(192, 88, 99, 0), 24},    // 6to4 relays
    {Address4(198, 18, 0, 0), 15},     // benchmarking
    {Address4(198, 51, 100, 0), 24},   // documentation
    {Address4(203, 0, 113, 0), 24},    // documentation
    {Address4(224, 0, 0, 0), 4},       // multicast
    {Address4(240, 0, 0, 0), 4},       // reserved, and the broadcast address
}};

bool In(uint32_t address, const Range4& range) { return (address >> (32 - range.bits)) == (range.first >> (32 - range.bits)); }

AddressClass Classify4(uint32_t address) {
  if (std::ranges::any_of(kLocal4, [&](const Range4& range) { return In(address, range); })) return AddressClass::kLocal;
  if (std::ranges::any_of(kSpecial4, [&](const Range4& range) { return In(address, range); })) return AddressClass::kSpecial;
  return AddressClass::kPublic;
}

uint32_t Four(std::span<const uint8_t> bytes, size_t at) {
  return Address4(bytes[at], bytes[at + 1], bytes[at + 2], bytes[at + 3]);
}

bool Zero(std::span<const uint8_t> bytes, size_t from, size_t to) {
  return std::ranges::all_of(bytes.subspan(from, to - from), [](uint8_t byte) { return byte == 0; });
}

AddressClass Classify6(std::span<const uint8_t> bytes) {
  // ::ffff:a.b.c.d is the IPv4 address itself.
  if (Zero(bytes, 0, 10) && bytes[10] == 0xff && bytes[11] == 0xff) return Classify4(Four(bytes, 12));
  // ::ffff:0:a.b.c.d, the translated form.
  if (Zero(bytes, 0, 8) && bytes[8] == 0xff && bytes[9] == 0xff && Zero(bytes, 10, 12)) return Classify4(Four(bytes, 12));
  // ::, ::1 and the old ::a.b.c.d form.
  if (Zero(bytes, 0, 15) && bytes[15] <= 1) return AddressClass::kLocal;
  if (Zero(bytes, 0, 12)) return AddressClass::kSpecial;
  if ((bytes[0] & 0xfe) == 0xfc) return AddressClass::kLocal;                              // unique local, fc00::/7
  if (bytes[0] == 0xfe && (bytes[1] & 0x80) == 0x80) return AddressClass::kLocal;          // link-local and site-local, fe80::/9
  if (bytes[0] == 0x20 && bytes[1] == 0x01 && bytes[2] == 0x0d && bytes[3] == 0xb8) return AddressClass::kLocal;  // documentation, 2001:db8::/32
  if (bytes[0] == 0x3f && bytes[1] == 0xff && (bytes[2] & 0xf0) == 0) return AddressClass::kLocal;                // documentation, 3fff::/20
  if (bytes[0] == 0xff) return AddressClass::kSpecial;                                     // multicast
  if (bytes[0] == 0x20 && bytes[1] == 0x02) return Classify4(Four(bytes, 2));              // 6to4
  if (bytes[0] == 0x20 && bytes[1] == 0x01 && bytes[2] == 0 && bytes[3] == 0) return AddressClass::kSpecial;     // Teredo
  if (bytes[0] == 0x00 && bytes[1] == 0x64 && bytes[2] == 0xff && bytes[3] == 0x9b) {
    if (Zero(bytes, 4, 12)) return Classify4(Four(bytes, 12));  // NAT64, 64:ff9b::/96
    return AddressClass::kLocal;                                // 64:ff9b:1::/48, a network's own translation, and the rest
  }
  if (bytes[0] == 0x01 && Zero(bytes, 1, 8)) return AddressClass::kSpecial;  // discard, 100::/64
  // Only 2000::/3 is global unicast.
  return (bytes[0] & 0xe0) == 0x20 ? AddressClass::kPublic : AddressClass::kSpecial;
}

}  // namespace

AddressClass ClassifyIpAddress(std::span<const uint8_t> bytes) {
  if (bytes.size() == 4) return Classify4(Four(bytes, 0));
  if (bytes.size() == 16) return Classify6(bytes);
  return AddressClass::kSpecial;
}

bool IsRefusedPeer(std::span<const uint8_t> bytes) {
  const AddressClass found = ClassifyIpAddress(bytes);
  return found != AddressClass::kPublic && !(bytes.size() == 4 && found == AddressClass::kLocal);
}

}  // namespace crescent::config
