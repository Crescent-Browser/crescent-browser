// Copyright 2026 Crescent Authors. MIT License.
// What a page of yours may fetch from (v0.2 step 7, row 22): the class of an IP address, and the check of an address a fetch is about to use. Design:
// docs/plans/v0.2/themes-boosts-mods.md, B4 ("Data sources, network and privacy"). The browser refuses a local address at the moment it connects (the network service's
// local network check, which looks at the address the name resolved to, on every redirect and every time), and uses these rules for what that check calls public
// and is not a place a feed lives.
//
// Pure, C++20, standard library only, no exceptions, no file I/O, no clock.
#pragma once

#include <cstdint>
#include <span>

namespace crescent::config {

enum class AddressClass {
  kPublic,   // an ordinary address of the internet
  kLocal,    // this computer or a local network: loopback, private, link-local, shared (carrier) and the like
  kSpecial,  // any other address that is not a place to fetch from: multicast, reserved, documentation, benchmarking, a translation of a local address
};

// `bytes` are the address's: 4 for IPv4, 16 for IPv6. Any other length is kSpecial. An IPv6 address that carries a private IPv4 one (mapped, translated, 6to4) is kLocal.
AddressClass ClassifyIpAddress(std::span<const uint8_t> bytes);

// Whether an answer that came from this address is not used. A plain IPv4 local address is not asked about here: the network service refuses it before anything is sent.
bool IsRefusedPeer(std::span<const uint8_t> bytes);

}  // namespace crescent::config
